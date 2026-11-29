#pragma once

#include "automation.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <memory>
#include <vector>

class ToonzScene;
class TXsheet;
class TXshColumn;

namespace GroundzeroAutomation {

// Limits of the notes tools (contract scene-structure section 6, SA-15).
constexpr int MaxNotesPerSheet = 256;
constexpr int MaxNoteChars     = 4096;
constexpr int MaxNoteRuns      = 256;
constexpr int MaxNoteRichChars = 16384;
constexpr int MaxNoteHtmlBytes = 65536;
constexpr int MaxNoteRow       = 999999;
constexpr int MaxNoteColumn    = 4095;
constexpr int NoteColorCount   = 7;

// One typed run of a note: the only markup the worker writes and reads back.
struct NoteRun final {
  QString text;
  bool bold      = false;
  bool italic    = false;
  bool underline = false;
  bool hasColor  = false;
  QColor color;
  int pointSize = 0;  // 0: the note's own size

  bool sameFormat(const NoteRun& other) const;
};

// What a note's HTML says: its plain text always, and its runs when the HTML
// stays inside the run model (`rich` false otherwise).
struct NoteText final {
  QString plain;
  bool rich = false;
  std::vector<NoteRun> runs;
};

// The HTML the worker writes for a note. Caller HTML is never accepted
// (D-SS-9); both functions refuse a text the notes profile does not admit
// with invalid_params, and HTML past 64 KiB with resource_limit.
QString noteHtmlFromPlain(const QString& text);
QString noteHtmlFromRuns(const std::vector<NoteRun>& runs);

// Parse note HTML with a document that refuses every resource request.
NoteText readNoteHtml(const QString& html);

// Why a note is outside the detached notes profile ("" when it is inside).
QString noteProblem(int colorIndex, int row, int column, const QString& html);

// The four note tools (note.list, .create, .update, .delete).
QJsonArray noteOperations();
QJsonValue executeNote(Context& context, const QString& method,
                       const QJsonObject& params);

// Admission of the current sheet's notes and of the scene's note colors
// (SA-15); invalid_params with details.reason otherwise.
void validateAutomationNotes(ToonzScene& scene);

// Keeps each note on its column through one request (D-SS-8). Built before a
// write handler runs, it remembers which column each note sits on; moveNotes()
// moves every note to the index its column has by then. A note whose column
// is gone keeps its position. Reads and scenes without notes cost nothing.
class NoteFollow final {
public:
  NoteFollow(Context& context, const QJsonObject& descriptor,
             const QJsonObject& params);
  ~NoteFollow();
  NoteFollow(const NoteFollow&)            = delete;
  NoteFollow& operator=(const NoteFollow&) = delete;

  // Moves the notes; later calls change nothing. Returns how many notes
  // moved or lost their column.
  int moveNotes();
  // moveNotes(), then writes the count into `result` when it has a
  // notes_reanchored field.
  void followNotes(QJsonValue& result);

private:
  struct Remembered;
  std::vector<Remembered> m_sheets;
  bool m_applied = false;
  int m_moved    = 0;
};

}  // namespace GroundzeroAutomation
