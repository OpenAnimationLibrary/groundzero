// Probes P-15 to P-17 of the notes slice (contract scene-structure section 10,
// w6-structure SA-14 to SA-16). They run only with GROUNDZERO_NOTES_PROBES=1
// and print one JSON line per measurement; the results are recorded outside
// the repository.
#include "automation.h"

#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txshsoundtextcolumn.h"
#include "toonz/txshsoundtextlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("notes probes: " + message);
}

void report(const QJsonObject& line) {
  std::cerr << "notes-probe "
            << QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString()
            << '\n';
}

// A document that refuses every resource the rich-text engine asks for and
// counts the requests.
class RefusingDocument final : public QTextDocument {
public:
  int requests = 0;

protected:
  QVariant loadResource(int, const QUrl&) override {
    ++requests;
    return QVariant();
  }
};

std::unique_ptr<ToonzScene> newScene(Context& context, const QString& name) {
  auto scene = std::make_unique<ToonzScene>();
  scene->setProject(context.project());
  scene->setScenePath(context.project()->getScenesPath() +
                      (name + ".tnz").toStdWString());
  return scene;
}

// P-15: the engine builds and parses note HTML in the worker, and a hostile
// text (an image, a linked and an imported style sheet) loads nothing: the
// only requests are the ones the refusing document counts.
void probeHtml() {
  RefusingDocument hostile;
  hostile.setHtml(
      "<html><head><link rel=\"stylesheet\" href=\"file:///etc/hosts\">"
      "<style>@import url(file:///etc/hosts);</style></head><body>"
      "<img src=\"file:///etc/hosts\"><a href=\"http://x\">link</a>"
      "<p>text</p></body></html>");
  RefusingDocument built;
  QTextCursor cursor(&built);
  cursor.insertText("one\ntwo");
  RefusingDocument parsed;
  parsed.setHtml(built.toHtml());
  report({{"probe", "P-15"},
          {"built_blocks", built.blockCount()},
          {"parsed_plain_text_equal",
           parsed.toPlainText() == built.toPlainText()},
          {"hostile_requests", hostile.requests},
          {"hostile_plain_text", hostile.toPlainText()}});
  require(parsed.toPlainText() == "one\ntwo", "built text did not parse back");
}

QStringList samples() {
  return {"plain",
          "line one\nline two\n\nline four",
          "tab\there",
          "quotes \"double\" 'single' & <angle> ",
          QString::fromUtf8("caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac \xf0\x9f\x98\x80"),
          "  leading and trailing  ",
          "double  space",
          QString::fromUtf8("nb\xc2\xa0sp")};
}

// P-16: note, annotation and mark text survive the scene stream.
void probeRoundTrip(Context& context) {
  auto scene = newScene(context, "p16");
  TXsheet* sheet = scene->getTopXsheet();
  QStringList html;
  for (const QString& text : samples()) {
    RefusingDocument document;
    QTextCursor cursor(&document);
    cursor.insertText(text);
    TXshNoteSet::Note note;
    note.m_text = document.toHtml();
    html << note.m_text;
    note.m_row = int(html.size());
    sheet->getNotes()->addNote(note);
  }
  auto* column = new TXshSoundTextColumn();
  column->setXsheet(sheet);
  QList<QString> texts;
  for (const QString& text : samples()) texts << text.left(1024);
  column->createSoundTextLevel(0, texts);
  sheet->insertColumn(0, column);
  column->setCellMark(2, 11);
  const TFilePath path = scene->getProject()->getScenesPath() + "p16.tnz";
  scene->saveCopy(path);
  ToonzScene reopened;
  reopened.setProject(scene->getProject());
  reopened.loadNoResources(path);
  TXsheet* back = reopened.getTopXsheet();
  bool notesEqual = back->getNotes()->getCount() == html.size();
  QStringList plain;
  for (int index = 0; notesEqual && index < html.size(); ++index) {
    notesEqual = back->getNotes()->getNoteHtmlText(index) == html[index];
    RefusingDocument document;
    document.setHtml(back->getNotes()->getNoteHtmlText(index));
    plain << document.toPlainText();
  }
  bool textsEqual = back->getColumn(0)->getSoundTextColumn() != nullptr;
  for (int row = 0; textsEqual && row < texts.size(); ++row) {
    const TXshCell cell = back->getCell(row, 0);
    textsEqual = cell.getSoundTextLevel() &&
                 cell.getSoundTextLevel()->getFrameText(
                     cell.m_frameId.getNumber() - 1) == texts[row];
  }
  const bool mark = back->getColumn(0)->getCellColumn() &&
                    back->getColumn(0)->getCellColumn()->getCellMark(2) == 11;
  QJsonArray plains;
  for (const QString& text : plain) plains.append(text);
  report({{"probe", "P-16"},
          {"note_html_equal", notesEqual},
          {"annotation_texts_equal", textsEqual},
          {"cell_mark_kept", mark},
          {"plain_texts", plains}});
  require(notesEqual && textsEqual && mark, "a text changed in the round trip");
}

// P-17: a native clone of a sound-text column shares the level; replacing the
// clone's level with a copy leaves the other column's text unchanged.
void probeSplit(Context& context) {
  auto scene = newScene(context, "p17");
  TXsheet* sheet = scene->getTopXsheet();
  auto* column   = new TXshSoundTextColumn();
  column->setXsheet(sheet);
  column->createSoundTextLevel(0, {"alpha", "beta"});
  sheet->insertColumn(0, column);
  TXshColumn* clone = column->clone();
  sheet->insertColumn(1, clone);
  const TXshCell first = sheet->getCell(0, 0);
  const TXshCell other = sheet->getCell(0, 1);
  const bool shared =
      first.m_level.getPointer() && first.m_level == other.m_level;
  TXshSoundTextLevel* source = first.getSoundTextLevel();
  TXshSoundTextLevel* copy   = new TXshSoundTextLevel(source->getName());
  copy->setType(SND_TXT_XSHLEVEL);
  for (int index = 0; index < 2; ++index)
    copy->setFrameText(index, source->getFrameText(index));
  for (int row = 0; row < 2; ++row)
    clone->getCellColumn()->setCell(
        row, TXshCell(copy, sheet->getCell(row, 1).m_frameId));
  copy->setFrameText(0, "changed");
  const bool firstKept = sheet->getCell(0, 0).getSoundTextLevel()->getFrameText(
                             0) == "alpha";
  const bool cloneEdited = sheet->getCell(0, 1).getSoundTextLevel()->getFrameText(
                               0) == "changed";
  report({{"probe", "P-17"},
          {"clone_shares_level", shared},
          {"first_column_unchanged_after_split", firstKept},
          {"clone_column_edited", cloneEdited}});
  require(shared && firstKept && cloneEdited, "the split did not isolate");
}

}  // namespace

void runAutomationAnnotationProbes(Context& context) {
  if (qEnvironmentVariable("GROUNDZERO_NOTES_PROBES") != "1") return;
  probeHtml();
  probeRoundTrip(context);
  probeSplit(context);
}

}  // namespace GroundzeroAutomation
