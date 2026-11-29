#pragma once

#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QString>
#include <QtGlobal>

#include <optional>
#include <vector>

namespace GroundzeroAutomation {

// What the journal keeps of an operation whose receipt was compacted: enough
// to refuse its retry with receipt_expired and to answer operation.status and
// operation.list, nothing of its result.
struct JournalStub final {
  QString operationId;
  QString method;
  // The SHA-256 of its arguments, as its 32 bytes. Any other size (a damaged
  // line) is held as 32 zero bytes, which no request matches.
  QByteArray argumentsSha256;
  QString authorityDigest;
  QString documentId;
  QString effectClass;
  QString writer;
  // The state it settled in; never empty (insert holds an empty one as
  // "interrupted").
  QString state;
  qint64 admittedSeq  = 0;
  qint64 admittedAtMs = 0;
  // The sequence of the newest line of the operation left in the journal.
  qint64 lastSeq = 0;
};

// The compacted operations of a journal, up to its 262,144 receipt stubs, in
// a few contiguous allocations: fixed 80-byte records ordered by admission,
// the ids and document ids as length-prefixed UTF-8 in one text block, the
// method, authority digest, effect class, writer and state interned in small
// tables, and an open-addressing table from id to record. One stub costs
// about 80 bytes of record, its id and 8 bytes of lookup, against some 340
// bytes of heap objects (and the fragmentation they bring) when each was a
// JournalOperation; removal rebuilds the text, so the table never holds
// the text of a stub that is gone.
class JournalStubTable final {
public:
  JournalStubTable();

  int size() const { return int(m_records.size()); }
  bool contains(const QString& operationId) const;
  std::optional<JournalStub> find(const QString& operationId) const;
  // The sequence at which the stub of `operationId` was admitted, or -1.
  qint64 admittedSeqOf(const QString& operationId) const;

  // Adds a stub in the order of its admission. A stub of the same id and
  // admission is rewritten in place; of another admission it replaces the
  // earlier one.
  void insert(const JournalStub& stub);
  // Removes the stubs of these ids, ignoring the ones not held; returns how
  // many were removed.
  int remove(const QSet<QString>& operationIds);
  void clear();

  // By position, 0 the oldest admission; index must be below size().
  JournalStub at(int index) const;
  QString operationIdAt(int index) const;
  qint64 admittedSeqAt(int index) const;
  qint64 lastSeqAt(int index) const;

  // The table as bytes, for the journal's checkpoint, and back. load() takes
  // nothing from bytes that are damaged (wrong sizes or offsets, a stub out
  // of order, a repeated id) and then returns false with the table empty.
  QByteArray serialize() const;
  bool load(const char* data, qsizetype size);

  // The bytes the table holds, including spare capacity.
  qint64 bytesHeld() const;

private:
  enum Field { Method, Authority, Effect, Writer, State, FieldCount };

  struct Record final {
    quint8 argumentsSha256[32];
    qint64 admittedSeq;
    qint64 admittedAtMs;
    // lastSeq - admittedSeq, held at the largest value that fits.
    quint32 lastSeqDelta;
    // Offsets of the id and the document id in the text block; the document
    // id of offset 0 is empty.
    quint32 idOffset;
    quint32 documentOffset;
    quint32 field[FieldCount];
  };

  // The values of one field, each once.
  struct Interned final {
    std::vector<QString> values;
    QHash<QString, quint32> index;
    quint32 add(const QString& value);
  };

  struct Text final {
    const char* data;
    qsizetype size;
  };

  Text textAt(quint32 offset) const;
  bool sameText(quint32 offset, const char* data, qsizetype size) const;
  // The offset of a document id's entry: the entry of the record before
  // `predecessor`'s position when it names the same document, else a new one.
  quint32 documentEntry(const QByteArray& utf8, qsizetype predecessor);
  int locate(const QByteArray& utf8Id) const;
  Record recordOf(const JournalStub& stub);
  JournalStub stubOf(const Record& record) const;
  bool slotsFull() const;
  // Fills the lookup table from the records; false when two share an id.
  bool rebuildSlots();
  // Removes the flagged records and the text only they used.
  void drop(const std::vector<bool>& dropped);

  std::vector<Record> m_records;
  std::vector<char> m_text;
  std::vector<quint32> m_slots;
  Interned m_fields[FieldCount];
};

}  // namespace GroundzeroAutomation
