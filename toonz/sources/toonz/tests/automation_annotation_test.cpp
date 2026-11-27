// Domain tests of the notes slice N1: note text and handles, notes following
// their columns, annotation-column text, cell marks and the admission.
#include "automation.h"
#include "automation_annotations.h"
#include "automation_dispatch.h"
#include "automation_notes.h"

#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "texception.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshsoundtextcolumn.h"
#include "toonz/txshsoundtextlevel.h"
#include "toonz/txsheet.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("annotations: " + message);
}

const QStringList Reads{"note.list",         "cell_mark.list", "scene.summary",
                        "storyboard.panels", "column.cells",   "column.kinds"};

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (!Reads.contains(method) && !params.contains("operation_id"))
    params.insert("operation_id", "note-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "note"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const QJsonObject response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QString code(Dispatcher& dispatcher, const QString& method,
             const QJsonObject& params) {
  return request(dispatcher, method, params)
      .value("error")
      .toObject()
      .value("code")
      .toString();
}

QJsonObject at(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

QJsonObject plain(const QString& text) {
  return {{"kind", "plain"}, {"text", text}};
}

QJsonObject position(int index) {
  return {{"kind", "position"}, {"index", index}};
}

QJsonObject anchor(int row, const QJsonObject& column) {
  return {{"row", row}, {"column", column}};
}

struct Fixture final {
  Context& context;
  Dispatcher dispatcher;
  Document& document;
  QStringList columns;

  explicit Fixture(Context& owner)
      : context(owner)
      , dispatcher(owner)
      , document(context.document(
            result(dispatcher, "scene.create",
                   {{"name", "Notes"}, {"width_px", 32}, {"height_px", 32}})
                .value("document_id")
                .toString())) {
    for (int index = 0; index < 3; ++index)
      columns << result(dispatcher, "column.create",
                        at(document, {{"name", QString("C%1").arg(index)}}))
                     .value("column_id")
                     .toString();
  }
  ~Fixture() { context.removeDocument(document.id); }
  Fixture(const Fixture&)            = delete;
  Fixture& operator=(const Fixture&) = delete;
  QJsonObject note(const QJsonObject& anchorValue, const QString& text,
                   int color = 0) {
    return result(dispatcher, "note.create",
                  at(document, {{"anchor", anchorValue},
                                {"color_index", color},
                                {"content", plain(text)}}))
        .value("note")
        .toObject();
  }
  QJsonObject list() { return result(dispatcher, "note.list", at(document)); }
  TXsheet* sheet() { return document.scene->getXsheet(); }
};

void noteTextIsWrittenByTheWorker(Context& context) {
  Fixture fixture(context);
  const QString hostile  = "<b>x</b> & <img src=\"file:///etc/hosts\">";
  const QJsonObject made = fixture.note(anchor(2, position(1)), hostile, 3);
  require(made.value("plain_text").toString() == hostile,
          "caller markup was not kept as text");
  require(
      !made.value("rich").isNull() && made.value("rich").toArray().size() == 1,
      "a plain note has one run");
  const TXshNoteSet::Note& stored = fixture.sheet()->getNotes()->m_notes.at(0);
  require(!stored.m_text.contains("<img"), "the worker stored caller HTML");
  require(code(fixture.dispatcher, "note.create",
               at(fixture.document, {{"anchor", anchor(0, position(0))},
                                     {"color_index", 0},
                                     {"content", plain("a\x01z")}})) ==
              "invalid_params",
          "a control character was accepted");
  const QJsonObject runs =
      result(fixture.dispatcher, "note.create",
             at(fixture.document,
                {{"anchor", anchor(0, position(0))},
                 {"color_index", 1},
                 {"content",
                  QJsonObject{
                      {"kind", "rich"},
                      {"runs",
                       QJsonArray{
                           QJsonObject{{"text", "Big "},
                                       {"bold", true},
                                       {"point_size", 18}},
                           QJsonObject{{"text", "red\nline"},
                                       {"italic", true},
                                       {"underline", true},
                                       {"color", QJsonObject{{"r", 255},
                                                             {"g", 0},
                                                             {"b", 0}}}}}}}}}))
          .value("note")
          .toObject();
  const QJsonArray back = runs.value("rich").toArray();
  require(back.size() == 2 && back.at(0).toObject().value("bold").toBool() &&
              back.at(0).toObject().value("point_size").toInt() == 18 &&
              back.at(1).toObject().value("text").toString() == "red\nline" &&
              back.at(1).toObject().value("color").toObject().value("r") == 255,
          "the runs did not read back");
  require(runs.value("plain_text").toString() == "Big red\nline",
          "the plain text of runs");
}

void editorHtmlOutsideTheModelReadsAsPlainText() {
  const NoteText image = readNoteHtml(
      "<html><body><p>one <img src=\"file:///x.png\"> two</p></body></html>");
  require(!image.rich && image.plain == "one  two", "an image was kept");
  const NoteText list =
      readNoteHtml("<html><body><ul><li>item</li></ul></body></html>");
  require(!list.rich && list.plain == "item", "a list was kept as runs");
  const NoteText editor = readNoteHtml(
      "<html><body style=\" font-family:'Arial'; font-size:13pt;\"><p "
      "style=\" margin-top:0px; margin-bottom:0px; margin-left:0px; "
      "margin-right:0px; -qt-block-indent:0; text-indent:0px;\">"
      "<span style=\" font-size:18pt; font-weight:600;\">Big</span> text</p>"
      "</body></html>");
  require(editor.rich && editor.runs.size() == 2 && editor.runs[0].bold &&
              editor.runs[0].pointSize == 18 && editor.runs[1].pointSize == 0,
          "an editor note's runs");
  bool refused = false;
  try {
    noteHtmlFromPlain(QString(5000, QChar('a')));
  } catch (const Error& error) {
    refused = error.code == "invalid_params";
  }
  require(refused, "5000 characters were accepted");
}

void handlesLimitsAndNoOps(Context& context) {
  Fixture fixture(context);
  const QJsonObject first  = fixture.note(anchor(0, position(0)), "one");
  const QJsonObject second = fixture.note(anchor(1, position(0)), "two");
  const QString firstId    = first.value("note_id").toString();
  const QString revision   = fixture.document.revisionText();
  result(
      fixture.dispatcher, "note.update",
      at(fixture.document, {{"note_id", firstId}, {"content", plain("one")}}));
  require(fixture.document.revisionText() == revision,
          "an identical update advanced the revision");
  result(fixture.dispatcher, "note.update",
         at(fixture.document, {{"note_id", firstId}, {"color_index", 4}}));
  require(fixture.sheet()->getNotes()->getNoteColorIndex(0) == 4, "color");
  require(
      code(fixture.dispatcher, "note.update",
           at(fixture.document, {{"note_id", firstId}})) == "invalid_params",
      "an empty update was accepted");
  result(fixture.dispatcher, "note.delete",
         at(fixture.document, {{"note_id", firstId}}));
  require(
      code(fixture.dispatcher, "note.delete",
           at(fixture.document, {{"note_id", firstId}})) == "invalid_handle",
      "a deleted handle was accepted");
  const QJsonArray rest = fixture.list().value("notes").toArray();
  require(
      rest.size() == 1 &&
          rest.at(0).toObject().value("note_id") == second.value("note_id") &&
          rest.at(0).toObject().value("index").toInt() == 0,
      "the other note lost its handle");
  for (int index = 1; index < MaxNotesPerSheet; ++index)
    fixture.note(anchor(index, position(0)), "n");
  require(
      code(fixture.dispatcher, "note.create",
           at(fixture.document, {{"anchor", anchor(0, position(0))},
                                 {"color_index", 0},
                                 {"content", plain("x")}})) == "resource_limit",
      "257 notes were accepted");
  const QJsonObject page = result(fixture.dispatcher, "note.list",
                                  at(fixture.document, {{"limit", 100}}));
  require(page.value("notes").toArray().size() == 100 &&
              page.value("next_offset").toInt() == 100 &&
              page.value("total").toInt() == 256,
          "paging");
}

void notesFollowTheirColumns(Context& context) {
  Fixture fixture(context);
  const QJsonObject onSecond =
      fixture.note(anchor(0, QJsonObject{{"kind", "column"},
                                         {"column_id", fixture.columns[1]}}),
                   "second");
  require(onSecond.value("anchor").toObject().value("column_position") == 1 &&
              onSecond.value("anchor").toObject().value("column_id") ==
                  fixture.columns[1],
          "the note is not on the second column");
  result(fixture.dispatcher, "column.create",
         at(fixture.document, {{"name", "New"}, {"position", 0}}));
  QJsonObject now = fixture.list().value("notes").toArray().at(0).toObject();
  require(now.value("anchor").toObject().value("column_position") == 2 &&
              now.value("anchor").toObject().value("column_id") ==
                  fixture.columns[1],
          "an insert did not move the note");
  const QJsonObject moved = result(
      fixture.dispatcher, "column.move",
      at(fixture.document, {{"column_ids", QJsonArray{fixture.columns[1]}},
                            {"before_position", 0}}));
  require(moved.value("notes_reanchored").toInt() == 1, "move count");
  now = fixture.list().value("notes").toArray().at(0).toObject();
  require(now.value("anchor").toObject().value("column_position") == 0,
          "a move did not carry the note");
  const QJsonObject deleted =
      result(fixture.dispatcher, "column.delete",
             at(fixture.document, {{"column_id", fixture.columns[1]}}));
  require(deleted.value("notes_reanchored").toInt() == 1, "delete count");
  now = fixture.list().value("notes").toArray().at(0).toObject();
  require(now.value("anchor").toObject().value("column_position") == 0,
          "a note on a deleted column left its position");
}

void notesBelongToTheirSheet(Context& context) {
  Fixture fixture(context);
  const QJsonObject created = result(
      fixture.dispatcher, "subxsheet.create",
      at(fixture.document,
         {{"name", "Inner"},
          {"column_position", 0},
          {"start_row", 0},
          {"source",
           QJsonObject{{"kind", "empty"}, {"camera", "match_parent"}}}}));
  const QJsonArray path{QJsonObject{
      {"column_id", created.value("instance_column_id")},
      {"level_id", created.value("definition").toObject().value("level_id")}}};
  const QJsonObject inner =
      result(fixture.dispatcher, "note.create",
             at(fixture.document, {{"sheet_path", path},
                                   {"anchor", anchor(3, position(0))},
                                   {"color_index", 2},
                                   {"content", plain("inside")}}));
  require(inner.value("scope").toObject().value("sheet_path") == path,
          "the write has no scope");
  require(fixture.list().value("notes").toArray().isEmpty(),
          "the note is on the top sheet");
  const QJsonObject listed =
      result(fixture.dispatcher, "note.list",
             at(fixture.document, {{"sheet_path", path}}));
  require(listed.value("notes").toArray().size() == 1, "the inner list");
  require(code(fixture.dispatcher, "note.delete",
               at(fixture.document,
                  {{"note_id", inner.value("note").toObject().value(
                                   "note_id")}})) == "invalid_handle",
          "a note of another sheet was reachable");
}

// A native annotation column holding the texts, one per row.
TXshSoundTextColumn* annotation(Fixture& fixture, int index,
                                const QList<QString>& texts) {
  auto* column = new TXshSoundTextColumn();
  column->setXsheet(fixture.sheet());
  column->createSoundTextLevel(0, texts);
  fixture.sheet()->insertColumn(index, column);
  return column;
}

QString rowText(TXsheet* sheet, int row, int column) {
  const TXshCell cell = sheet->getCell(row, column);
  return cell.getSoundTextLevel() ? cell.getSoundTextLevel()->getFrameText(
                                        cell.m_frameId.getNumber() - 1)
                                  : QString("<empty>");
}

void annotationTextIsSetHeldAndSplit(Context& context) {
  Fixture fixture(context);
  TXshSoundTextColumn* first = annotation(fixture, 0, {"alpha", "beta"});
  TXshColumn* clone          = first->clone();
  fixture.sheet()->insertColumn(1, clone);
  const QString second = fixture.document.idForColumn(clone);
  const QString handle = fixture.document.idForColumn(first);
  require(code(fixture.dispatcher, "annotation_column.set_text",
               at(fixture.document,
                  {{"column_id", fixture.columns[0]},
                   {"runs",
                    QJsonArray{QJsonObject{
                        {"start_row", 0}, {"length", 1}, {"text", "x"}}}}})) ==
              "incompatible_column",
          "a level column took annotation text");
  const QJsonObject set = result(
      fixture.dispatcher, "annotation_column.set_text",
      at(fixture.document,
         {{"column_id", second},
          {"overwrite", true},
          {"runs",
           QJsonArray{
               QJsonObject{{"start_row", 1}, {"length", 4}, {"text", "held"}},
               QJsonObject{
                   {"start_row", 0}, {"length", 1}, {"text", "changed"}}}}}));
  require(set.value("rows_changed").toInt() == 5, "rows changed");
  require(rowText(fixture.sheet(), 0, 0) == "alpha" &&
              rowText(fixture.sheet(), 1, 0) == "beta",
          "the shared level of the other column changed");
  require(rowText(fixture.sheet(), 0, 1) == "changed" &&
              rowText(fixture.sheet(), 4, 1) == "held",
          "the clone's text");
  require(fixture.sheet()->getCell(1, 1) == fixture.sheet()->getCell(4, 1),
          "a held text is not one cell");
  require(set.value("column").toObject().value("texts").toInt() == 2,
          "texts count");
  require(code(fixture.dispatcher, "annotation_column.set_text",
               at(fixture.document,
                  {{"column_id", handle},
                   {"runs", QJsonArray{QJsonObject{{"start_row", 0},
                                                   {"length", 1},
                                                   {"text", "again"}}}}})) ==
              "occupied_cells",
          "occupied rows were overwritten");
  result(fixture.dispatcher, "annotation_column.set_text",
         at(fixture.document,
            {{"column_id", handle},
             {"runs",
              QJsonArray{QJsonObject{
                  {"start_row", 0}, {"length", 2}, {"text", QJsonValue()}}}}}));
  require(fixture.sheet()->getCell(0, 0).isEmpty() &&
              fixture.sheet()->getCell(1, 0).isEmpty(),
          "a null text did not clear");
}

void cellMarksAreSetListedAndDefined(Context& context) {
  Fixture fixture(context);
  const QJsonObject set = result(
      fixture.dispatcher, "cell_mark.set",
      at(fixture.document,
         {{"column_id", fixture.columns[0]},
          {"marks", QJsonArray{QJsonObject{{"row", 2}, {"mark_id", 11}},
                               QJsonObject{{"row", 5}, {"mark_id", 0}}}}}));
  require(set.value("changed").toInt() == 2, "marks changed");
  require(code(fixture.dispatcher, "cell_mark.set",
               at(fixture.document,
                  {{"column_id", fixture.columns[0]},
                   {"marks",
                    QJsonArray{QJsonObject{{"row", 2}, {"mark_id", 1}},
                               QJsonObject{{"row", 2}, {"mark_id", 2}}}}})) ==
              "invalid_params",
          "a row named twice");
  result(fixture.dispatcher, "cell_mark.set",
         at(fixture.document,
            {{"column_id", fixture.columns[0]},
             {"marks", QJsonArray{QJsonObject{{"row", 5},
                                              {"mark_id", QJsonValue()}}}}}));
  const QJsonObject listed =
      result(fixture.dispatcher, "cell_mark.list",
             at(fixture.document, {{"start_row", 0}, {"length", 10}}));
  const QJsonArray marks = listed.value("columns")
                               .toArray()
                               .at(0)
                               .toObject()
                               .value("marks")
                               .toArray();
  require(listed.value("definitions").toArray().size() == 12 &&
              marks.size() == 1 &&
              marks.at(0).toObject().value("mark_id").toInt() == 11,
          "the listed marks");
  fixture.sheet()->getColumn(0)->getCellColumn()->setCellMark(1, 12);
  require(code(fixture.dispatcher, "cell_mark.list",
               at(fixture.document, {{"start_row", 0}, {"length", 10}})) ==
              "unsupported_content",
          "a mark outside the definitions was listed");
  const QString revision = fixture.document.revisionText();
  const QJsonObject defined =
      result(fixture.dispatcher, "cell_mark.define",
             at(fixture.document,
                {{"mark_id", 3},
                 {"name", QString::fromUtf8("Caf\xc3\xa9")},
                 {"color", QJsonObject{{"r", 1}, {"g", 2}, {"b", 3}}}}));
  require(
      !defined.value("is_default_set").toBool() &&
          fixture.document.scene->getProperties()->getCellMark(3).color.b == 3,
      "the definition was not written");
  require(revision != fixture.document.revisionText(), "revision");
}

void admissionRefusesWhatTheLoadersCannotHold(Context& context) {
  Fixture fixture(context);
  validateAutomationAnnotations(*fixture.document.scene);
  const auto refuses = [&](const std::string& what) {
    bool refused = false;
    try {
      validateAutomationAnnotations(*fixture.document.scene);
    } catch (const Error& error) {
      refused = error.code == "invalid_params";
    }
    require(refused, what + " was admitted");
  };
  TXshNoteSet::Note note;
  note.m_text = noteHtmlFromPlain("n");
  fixture.sheet()->getNotes()->addNote(note);
  fixture.sheet()->getNotes()->setNoteColorIndex(0, 9);
  refuses("note color 9");
  fixture.sheet()->getNotes()->setNoteColorIndex(0, 0);
  validateAutomationAnnotations(*fixture.document.scene);
  fixture.sheet()->getColumn(0)->getCellColumn()->setCellMark(0, 12);
  refuses("mark 12");
  fixture.sheet()->getColumn(0)->getCellColumn()->clearCellMarks();
  TXshSoundTextColumn* column = annotation(fixture, 0, {"a"});
  validateAutomationAnnotations(*fixture.document.scene);
  column->setCell(
      3, TXshCell(column->getCell(0).m_level.getPointer(), TFrameId(5)));
  refuses("an annotation frame past its texts");
}

// A scene file listing more note colors, cell marks or color filters than the
// model holds fails to load; it used to write past the lists.
void loadersRefuseOverlongLists(Context& context) {
  Fixture fixture(context);
  ToonzScene& scene = *fixture.document.scene;
  scene.getProperties()->setCellMark({"Edited", TPixel32(1, 2, 3)}, 0);
  scene.getProperties()->setColorFilter({"Edited", TPixel32(1, 2, 3)}, 1);
  const TFilePath path = scene.getProject()->getScenesPath() + "lists.tnz";
  scene.saveCopy(path);
  QFile file(path.getQString());
  require(file.open(QIODevice::ReadOnly), "cannot read the saved scene");
  const QByteArray saved = file.readAll();
  file.close();
  const std::pair<const char*, const char*> edits[] = {
      {"</noteColors>", " 1 2 3 255 </noteColors>"},
      {"</cellMarks>", " extra 1 2 3 255 </cellMarks>"},
      {"</colorFilters>", " extra 1 2 3 255 </colorFilters>"}};
  int number = 0;
  for (const auto& edit : edits) {
    require(saved.contains(edit.first), "the saved scene lacks a list");
    QByteArray damaged = saved;
    damaged.replace(edit.first, edit.second);
    const TFilePath target =
        scene.getProject()->getScenesPath() +
        ("lists-" + QString::number(++number) + ".tnz").toStdWString();
    QFile out(target.getQString());
    require(out.open(QIODevice::WriteOnly), "cannot write a damaged scene");
    out.write(damaged);
    out.close();
    ToonzScene reopened;
    reopened.setProject(scene.getProject());
    bool refused = false;
    try {
      reopened.loadNoResources(target);
    } catch (const TException&) {
      refused = true;
    }
    require(refused, std::string("a longer list loaded: ") + edit.first);
  }
}

// A column file can carry a cell with frame number 0 or less; reading or
// writing its text indexed before the level's list.
void soundTextLevelHoldsNothingBeforeTheFirstFrame() {
  TXshSoundTextLevelP level = new TXshSoundTextLevel(L"texts");
  level->setFrameText(0, "first");
  level->setFrameText(-1, "before");
  require(level->getFrameText(-1).isEmpty() &&
              level->getFrameText(-7).isEmpty(),
          "text was read before the first frame");
  require(level->getFrameText(0) == "first",
          "a write before the first frame changed the first text");
  TXshSoundTextLevelP empty = new TXshSoundTextLevel(L"empty");
  empty->setFrameText(-1, "before");
  require(empty->getFrameText(0).isEmpty() && empty->getFrameText(-1).isEmpty(),
          "a write before the first frame made text");
}

void annotationColumnsAreMadeReadAndDeleted(Context& context) {
  Fixture fixture(context);
  const QJsonObject made = result(
      fixture.dispatcher, "column.create",
      at(fixture.document,
         {{"name", "Dialogue"}, {"position", 1}, {"kind", "annotation"}}));
  require(made.value("kind").toString() == "annotation" &&
              made.value("position").toInt() == 1,
          "the new column is not an annotation column");
  const QString column = made.value("column_id").toString();
  result(
      fixture.dispatcher, "annotation_column.set_text",
      at(fixture.document,
         {{"column_id", column},
          {"runs",
           QJsonArray{
               QJsonObject{{"start_row", 2}, {"length", 3}, {"text", "hello"}},
               QJsonObject{
                   {"start_row", 5}, {"length", 1}, {"text", "bye"}}}}}));
  const QJsonObject cells = result(fixture.dispatcher, "column.cells",
                                   {{"document_id", fixture.document.id},
                                    {"column_id", column},
                                    {"start_frame", 0},
                                    {"length", 8}});
  const QJsonArray runs   = cells.value("text_runs").toArray();
  require(runs.size() == 2 &&
              runs.at(0).toObject().value("start_row").toInt() == 2 &&
              runs.at(0).toObject().value("end_row").toInt() == 4 &&
              runs.at(0).toObject().value("text").toString() == "hello" &&
              runs.at(1).toObject().value("text").toString() == "bye",
          "the held text is not one run");
  require(!cells.value("cells").toArray().at(2).toObject().contains("level_id"),
          "an annotation cell shows a level handle");
  const QJsonObject clipped = result(fixture.dispatcher, "column.cells",
                                     {{"document_id", fixture.document.id},
                                      {"column_id", column},
                                      {"start_frame", 3},
                                      {"length", 2}});
  require(clipped.value("text_runs").toArray().size() == 1 &&
              clipped.value("text_runs")
                      .toArray()
                      .at(0)
                      .toObject()
                      .value("start_row")
                      .toInt() == 3,
          "the run is not clipped to the interval");
  bool listed = false;
  for (const QJsonValue& kind :
       result(fixture.dispatcher, "column.kinds", {}).value("kinds").toArray())
    if (kind.toObject().value("kind") == "annotation")
      listed = kind.toObject().value("creatable").toBool() &&
               kind.toObject().value("create_tool") == "column.create";
  require(listed, "column.kinds does not list annotation as creatable");
  result(fixture.dispatcher, "column.delete",
         at(fixture.document, {{"column_id", column}}));
  require(!fixture.document.columns.contains(column),
          "the annotation column was not deleted");
}

void storyboardPanelsBelongToTheirSheet(Context& context) {
  Fixture fixture(context);
  const QJsonObject created = result(
      fixture.dispatcher, "subxsheet.create",
      at(fixture.document,
         {{"name", "Inner"},
          {"column_position", 0},
          {"start_row", 0},
          {"source",
           QJsonObject{{"kind", "empty"}, {"camera", "match_parent"}}}}));
  const QJsonArray path{QJsonObject{
      {"column_id", created.value("instance_column_id")},
      {"level_id", created.value("definition").toObject().value("level_id")}}};
  const QJsonObject panel =
      result(fixture.dispatcher, "storyboard.panel.create",
             at(fixture.document,
                {{"sheet_path", path},
                 {"panel_frame", 4},
                 {"caption", "Inside"},
                 {"notes", ""},
                 {"color", QJsonObject{{"r", 1}, {"g", 2}, {"b", 3}}}}));
  require(panel.value("scope").toObject().value("sheet_path") == path,
          "the panel write has no scope");
  require(result(fixture.dispatcher, "storyboard.panels", at(fixture.document))
              .value("panels")
              .toArray()
              .isEmpty(),
          "the panel is on the top sheet");
  const QJsonObject inner =
      result(fixture.dispatcher, "storyboard.panels",
             at(fixture.document, {{"sheet_path", path}}));
  require(inner.value("panels").toArray().size() == 1, "the inner panels");
  result(fixture.dispatcher, "storyboard.panel.delete",
         at(fixture.document, {{"sheet_path", path}, {"panel_frame", 4}}));
  require(
      fixture.document.scene->getTopXsheet()->getNavigationTags() != nullptr,
      "the top sheet lost its tags");
}

}  // namespace

void runAutomationAnnotationTests(Context& context) {
  storyboardPanelsBelongToTheirSheet(context);
  annotationColumnsAreMadeReadAndDeleted(context);
  loadersRefuseOverlongLists(context);
  soundTextLevelHoldsNothingBeforeTheFirstFrame();
  editorHtmlOutsideTheModelReadsAsPlainText();
  noteTextIsWrittenByTheWorker(context);
  handlesLimitsAndNoOps(context);
  notesFollowTheirColumns(context);
  notesBelongToTheirSheet(context);
  annotationTextIsSetHeldAndSplit(context);
  cellMarksAreSetListedAndDefined(context);
  admissionRefusesWhatTheLoadersCannotHold(context);
}

}  // namespace GroundzeroAutomation
