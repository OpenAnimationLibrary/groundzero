#include "automation_journal_stubs.h"

#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

constexpr quint32 TableMagic        = 0x534a5a47;  // "GZJS", little-endian
constexpr quint32 TableVersion      = 1;
constexpr qsizetype WireRecordBytes = 80;
constexpr std::size_t MinimumGrowth = 4096;

static_assert(sizeof(quint32) == 4 && sizeof(qint64) == 8,
              "the table's wire format assumes these sizes");

// FNV-1a over the bytes, folded to 32 bits.
quint32 hashOf(const char* data, qsizetype size) {
  quint64 hash = 14695981039346656037ull;
  for (qsizetype index = 0; index < size; ++index) {
    hash ^= static_cast<unsigned char>(data[index]);
    hash *= 1099511628211ull;
  }
  return quint32(hash ^ (hash >> 32));
}

// Growth by an eighth, so the spare capacity of a table near its limit stays
// small; a vector that doubles would hold up to twice what it needs.
template <class Vector>
void reserveFor(Vector& vector, std::size_t needed) {
  if (vector.capacity() >= needed) return;
  vector.reserve(std::max(
      needed, vector.capacity() + vector.capacity() / 8 + MinimumGrowth));
}

// A length-prefixed entry of the text block; returns its offset.
quint32 appendEntry(std::vector<char>& block, const char* data,
                    qsizetype size) {
  if (block.size() + 4 + std::size_t(size) >
      std::numeric_limits<quint32>::max())
    throw std::length_error(
        "The journal's stub table holds more than 4 GiB of text.");
  const quint32 offset = quint32(block.size());
  reserveFor(block, block.size() + 4 + std::size_t(size));
  const quint32 length = qToLittleEndian(quint32(size));
  const char* prefix   = reinterpret_cast<const char*>(&length);
  block.insert(block.end(), prefix, prefix + 4);
  if (size > 0) block.insert(block.end(), data, data + size);
  return offset;
}

class Sink final {
public:
  explicit Sink(QByteArray& bytes) : m_bytes(bytes) {}
  void raw(const void* data, qsizetype size) {
    m_bytes.append(static_cast<const char*>(data), size);
  }
  void u32(quint32 value) {
    const quint32 little = qToLittleEndian(value);
    raw(&little, 4);
  }
  void i64(qint64 value) {
    const qint64 little = qToLittleEndian(value);
    raw(&little, 8);
  }

private:
  QByteArray& m_bytes;
};

class Source final {
public:
  Source(const char* data, qsizetype size) : m_data(data), m_size(size) {}
  qsizetype remaining() const { return m_size - m_position; }
  // The next `size` bytes, or null when fewer are left.
  const char* take(qsizetype size) {
    if (size < 0 || size > remaining()) return nullptr;
    const char* at = m_data + m_position;
    m_position += size;
    return at;
  }
  bool u32(quint32& value) {
    const char* at = take(4);
    if (!at) return false;
    std::memcpy(&value, at, 4);
    value = qFromLittleEndian(value);
    return true;
  }
  bool i64(qint64& value) {
    const char* at = take(8);
    if (!at) return false;
    std::memcpy(&value, at, 8);
    value = qFromLittleEndian(value);
    return true;
  }

private:
  const char* m_data;
  qsizetype m_size;
  qsizetype m_position = 0;
};

}  // namespace

quint32 JournalStubTable::Interned::add(const QString& value) {
  const auto found = index.constFind(value);
  if (found != index.constEnd()) return *found;
  const quint32 id = quint32(values.size());
  values.push_back(value);
  index.insert(value, id);
  return id;
}

JournalStubTable::JournalStubTable() { clear(); }

void JournalStubTable::clear() {
  std::vector<Record>().swap(m_records);
  std::vector<quint32>().swap(m_slots);
  std::vector<char>().swap(m_text);
  for (Interned& field : m_fields) field = Interned();
  // Offset 0 is the empty text, the document id of a stub without one.
  appendEntry(m_text, nullptr, 0);
}

JournalStubTable::Text JournalStubTable::textAt(quint32 offset) const {
  quint32 length = 0;
  std::memcpy(&length, m_text.data() + offset, 4);
  return {m_text.data() + offset + 4, qsizetype(qFromLittleEndian(length))};
}

bool JournalStubTable::sameText(quint32 offset, const char* data,
                                qsizetype size) const {
  const Text text = textAt(offset);
  return text.size == size &&
         (size == 0 || std::memcmp(text.data, data, size_t(size)) == 0);
}

quint32 JournalStubTable::documentEntry(const QByteArray& utf8,
                                        qsizetype predecessor) {
  if (utf8.isEmpty()) return 0;
  if (predecessor >= 0) {
    const quint32 shared = m_records[std::size_t(predecessor)].documentOffset;
    if (shared != 0 && sameText(shared, utf8.constData(), utf8.size()))
      return shared;
  }
  return appendEntry(m_text, utf8.constData(), utf8.size());
}

int JournalStubTable::locate(const QByteArray& utf8Id) const {
  if (m_slots.empty()) return -1;
  const std::size_t mask = m_slots.size() - 1;
  std::size_t slot       = hashOf(utf8Id.constData(), utf8Id.size()) & mask;
  for (; m_slots[slot] != 0; slot = (slot + 1) & mask) {
    const Record& record = m_records[m_slots[slot] - 1];
    if (sameText(record.idOffset, utf8Id.constData(), utf8Id.size()))
      return int(m_slots[slot] - 1);
  }
  return -1;
}

bool JournalStubTable::slotsFull() const {
  return m_records.size() * 10 > m_slots.size() * 7;
}

bool JournalStubTable::rebuildSlots() {
  std::size_t capacity = 16;
  while (capacity * 7 < m_records.size() * 10) capacity *= 2;
  m_slots.assign(capacity, 0);
  const std::size_t mask = capacity - 1;
  for (std::size_t index = 0; index < m_records.size(); ++index) {
    const Text id    = textAt(m_records[index].idOffset);
    std::size_t slot = hashOf(id.data, id.size) & mask;
    for (; m_slots[slot] != 0; slot = (slot + 1) & mask) {
      if (sameText(m_records[m_slots[slot] - 1].idOffset, id.data, id.size)) {
        std::vector<quint32>().swap(m_slots);
        return false;
      }
    }
    m_slots[slot] = quint32(index + 1);
  }
  return true;
}

JournalStubTable::Record JournalStubTable::recordOf(const JournalStub& stub) {
  Record record{};
  if (stub.argumentsSha256.size() == int(sizeof(record.argumentsSha256)))
    std::memcpy(record.argumentsSha256, stub.argumentsSha256.constData(),
                sizeof(record.argumentsSha256));
  record.admittedSeq  = stub.admittedSeq;
  record.admittedAtMs = stub.admittedAtMs;
  const qint64 delta  = stub.lastSeq - stub.admittedSeq;
  record.lastSeqDelta = quint32(
      std::clamp<qint64>(delta, 0, std::numeric_limits<quint32>::max()));
  record.field[Method]    = m_fields[Method].add(stub.method);
  record.field[Authority] = m_fields[Authority].add(stub.authorityDigest);
  record.field[Effect]    = m_fields[Effect].add(stub.effectClass);
  record.field[Writer]    = m_fields[Writer].add(stub.writer);
  record.field[State]     = m_fields[State].add(
      stub.state.isEmpty() ? QString("interrupted") : stub.state);
  return record;
}

JournalStub JournalStubTable::stubOf(const Record& record) const {
  JournalStub stub;
  const Text id       = textAt(record.idOffset);
  stub.operationId    = QString::fromUtf8(id.data, id.size);
  const Text document = textAt(record.documentOffset);
  stub.documentId     = QString::fromUtf8(document.data, document.size);
  stub.argumentsSha256 =
      QByteArray(reinterpret_cast<const char*>(record.argumentsSha256),
                 int(sizeof(record.argumentsSha256)));
  stub.method          = m_fields[Method].values[record.field[Method]];
  stub.authorityDigest = m_fields[Authority].values[record.field[Authority]];
  stub.effectClass     = m_fields[Effect].values[record.field[Effect]];
  stub.writer          = m_fields[Writer].values[record.field[Writer]];
  stub.state           = m_fields[State].values[record.field[State]];
  stub.admittedSeq     = record.admittedSeq;
  stub.admittedAtMs    = record.admittedAtMs;
  stub.lastSeq         = record.admittedSeq + record.lastSeqDelta;
  return stub;
}

bool JournalStubTable::contains(const QString& operationId) const {
  return locate(operationId.toUtf8()) >= 0;
}

std::optional<JournalStub> JournalStubTable::find(
    const QString& operationId) const {
  const int index = locate(operationId.toUtf8());
  if (index < 0) return std::nullopt;
  return stubOf(m_records[std::size_t(index)]);
}

qint64 JournalStubTable::admittedSeqOf(const QString& operationId) const {
  const int index = locate(operationId.toUtf8());
  return index < 0 ? -1 : m_records[std::size_t(index)].admittedSeq;
}

void JournalStubTable::insert(const JournalStub& stub) {
  const QByteArray id = stub.operationId.toUtf8();
  int existing        = locate(id);
  if (existing >= 0 &&
      m_records[std::size_t(existing)].admittedSeq != stub.admittedSeq) {
    std::vector<bool> dropped(m_records.size(), false);
    dropped[std::size_t(existing)] = true;
    drop(dropped);
    existing = -1;
  }
  Record record             = recordOf(stub);
  const QByteArray document = stub.documentId.toUtf8();
  if (existing >= 0) {
    // The same admission read again: its id entry stays where it is.
    const std::size_t index = std::size_t(existing);
    record.idOffset         = m_records[index].idOffset;
    record.documentOffset =
        m_records[index].documentOffset != 0 &&
                sameText(m_records[index].documentOffset, document.constData(),
                         document.size())
            ? m_records[index].documentOffset
            : documentEntry(document, -1);
    m_records[index] = record;
    return;
  }
  const auto position = std::upper_bound(
      m_records.begin(), m_records.end(), stub.admittedSeq,
      [](qint64 seq, const Record& other) { return seq < other.admittedSeq; });
  const std::size_t place = std::size_t(position - m_records.begin());
  record.documentOffset   = documentEntry(document, qsizetype(place) - 1);
  record.idOffset         = appendEntry(m_text, id.constData(), id.size());
  reserveFor(m_records, m_records.size() + 1);
  m_records.insert(m_records.begin() + qsizetype(place), record);
  const bool appended = place + 1 == m_records.size();
  if (appended && !slotsFull() && !m_slots.empty()) {
    const std::size_t mask = m_slots.size() - 1;
    std::size_t slot       = hashOf(id.constData(), id.size()) & mask;
    while (m_slots[slot] != 0) slot = (slot + 1) & mask;
    m_slots[slot] = quint32(place + 1);
    return;
  }
  rebuildSlots();
}

int JournalStubTable::remove(const QSet<QString>& operationIds) {
  std::vector<bool> dropped(m_records.size(), false);
  int removed = 0;
  for (const QString& id : operationIds) {
    const int index = locate(id.toUtf8());
    if (index < 0 || dropped[std::size_t(index)]) continue;
    dropped[std::size_t(index)] = true;
    ++removed;
  }
  if (removed > 0) drop(dropped);
  return removed;
}

void JournalStubTable::drop(const std::vector<bool>& dropped) {
  std::vector<char> text;
  text.reserve(m_text.size());
  appendEntry(text, nullptr, 0);
  quint32 lastSource = 0;
  quint32 lastTarget = 0;
  std::size_t kept   = 0;
  for (std::size_t index = 0; index < m_records.size(); ++index) {
    if (dropped[index]) continue;
    Record record   = m_records[index];
    const Text id   = textAt(record.idOffset);
    record.idOffset = appendEntry(text, id.data, id.size);
    if (record.documentOffset != 0) {
      if (record.documentOffset != lastSource) {
        const Text document = textAt(record.documentOffset);
        lastSource          = record.documentOffset;
        lastTarget          = appendEntry(text, document.data, document.size);
      }
      record.documentOffset = lastTarget;
    }
    m_records[kept++] = record;
  }
  m_records.resize(kept);
  m_text = std::move(text);
  rebuildSlots();
}

JournalStub JournalStubTable::at(int index) const {
  return stubOf(m_records[std::size_t(index)]);
}

QString JournalStubTable::operationIdAt(int index) const {
  const Text id = textAt(m_records[std::size_t(index)].idOffset);
  return QString::fromUtf8(id.data, id.size);
}

qint64 JournalStubTable::admittedSeqAt(int index) const {
  return m_records[std::size_t(index)].admittedSeq;
}

qint64 JournalStubTable::lastSeqAt(int index) const {
  const Record& record = m_records[std::size_t(index)];
  return record.admittedSeq + record.lastSeqDelta;
}

QByteArray JournalStubTable::serialize() const {
  QByteArray bytes;
  bytes.reserve(qsizetype(16 + m_records.size() * WireRecordBytes +
                          m_text.size() + 4096));
  Sink sink(bytes);
  sink.u32(TableMagic);
  sink.u32(TableVersion);
  sink.u32(quint32(m_records.size()));
  sink.u32(quint32(m_text.size()));
  for (const Interned& field : m_fields) {
    sink.u32(quint32(field.values.size()));
    for (const QString& value : field.values) {
      const QByteArray utf8 = value.toUtf8();
      sink.u32(quint32(utf8.size()));
      sink.raw(utf8.constData(), utf8.size());
    }
  }
  for (const Record& record : m_records) {
    sink.raw(record.argumentsSha256, sizeof(record.argumentsSha256));
    sink.i64(record.admittedSeq);
    sink.i64(record.admittedAtMs);
    sink.u32(record.lastSeqDelta);
    sink.u32(record.idOffset);
    sink.u32(record.documentOffset);
    for (const quint32 value : record.field) sink.u32(value);
  }
  sink.raw(m_text.data(), qsizetype(m_text.size()));
  return bytes;
}

bool JournalStubTable::load(const char* data, qsizetype size) {
  clear();
  Source source(data, size);
  quint32 magic    = 0;
  quint32 version  = 0;
  quint32 count    = 0;
  quint32 textSize = 0;
  if (!source.u32(magic) || !source.u32(version) || !source.u32(count) ||
      !source.u32(textSize) || magic != TableMagic || version != TableVersion) {
    clear();
    return false;
  }
  for (Interned& field : m_fields) {
    quint32 values = 0;
    if (!source.u32(values) || qsizetype(values) > source.remaining() / 4) {
      clear();
      return false;
    }
    for (quint32 value = 0; value < values; ++value) {
      quint32 length   = 0;
      const char* text = source.u32(length) ? source.take(length) : nullptr;
      if (!text) {
        clear();
        return false;
      }
      field.values.push_back(QString::fromUtf8(text, qsizetype(length)));
      field.index.insert(field.values.back(), value);
    }
  }
  if (qsizetype(count) > source.remaining() / WireRecordBytes ||
      source.remaining() !=
          qsizetype(count) * WireRecordBytes + qsizetype(textSize)) {
    clear();
    return false;
  }
  m_records.reserve(count);
  qint64 previous = std::numeric_limits<qint64>::min();
  for (quint32 index = 0; index < count; ++index) {
    Record record{};
    std::memcpy(record.argumentsSha256, source.take(32), 32);
    source.i64(record.admittedSeq);
    source.i64(record.admittedAtMs);
    source.u32(record.lastSeqDelta);
    source.u32(record.idOffset);
    source.u32(record.documentOffset);
    bool fields = true;
    for (int field = 0; field < FieldCount; ++field) {
      source.u32(record.field[field]);
      fields = fields && record.field[field] < m_fields[field].values.size();
    }
    const bool inOrder = record.admittedSeq >= previous;
    previous           = record.admittedSeq;
    if (!fields || !inOrder) {
      clear();
      return false;
    }
    m_records.push_back(record);
  }
  const char* text = source.take(textSize);
  m_text.assign(text, text + textSize);
  const auto entryFits = [this](quint32 offset) {
    return std::size_t(offset) + 4 <= m_text.size() &&
           std::size_t(offset) + 4 + textAt(offset).size <= m_text.size();
  };
  bool texts = m_text.size() >= 4 && textAt(0).size == 0;
  for (const Record& record : m_records)
    texts =
        texts && entryFits(record.idOffset) && entryFits(record.documentOffset);
  if (!texts || !rebuildSlots()) {
    clear();
    return false;
  }
  return true;
}

qint64 JournalStubTable::bytesHeld() const {
  qint64 bytes = qint64(m_records.capacity() * sizeof(Record) +
                        m_text.capacity() + m_slots.capacity() * 4);
  for (const Interned& field : m_fields)
    for (const QString& value : field.values) bytes += 2 * value.size() + 64;
  return bytes;
}

}  // namespace GroundzeroAutomation
