#pragma once

// One traversal of the root scene writes both the JSON that live.inspect
// shows and the byte stream the document fingerprint digests, so the
// fingerprint covers exactly what inspect shows (R-S1, R-S3). A write's
// freshness check runs the traversal in Digest mode, which builds no JSON.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <vector>

namespace GroundzeroAutomation {
namespace Live {

class SnapshotWriter final {
public:
  enum class Mode { Digest, View };

  explicit SnapshotWriter(Mode mode);

  bool view() const { return m_mode == Mode::View; }
  // A field of the current object; with a null key, an item of the current
  // array.
  void number(const char* key, double value);
  void integer(const char* key, qint64 value);
  void boolean(const char* key, bool value);
  void string(const char* key, const QString& value);
  // A live handle: shown as `id`, digested as the member's identity, so a
  // re-issue of handles alone leaves the bytes as they were (the fingerprint
  // still moves: it also digests the membership).
  void handle(const char* key, const void* member, const QString& id);
  // A value already built as JSON (for example a domain's section), digested
  // by its structure.
  void json(const char* key, const QJsonValue& value);
  // Bytes inside the fingerprint that live.inspect shows only as their size
  // (AM-LC-2-2: hint, note and thumbnail bytes): digested as they are, so a
  // section that did not change is compared, not hashed again.
  void opaque(const char* key, const QByteArray& value);
  // Shown by live.inspect but outside the fingerprint: view state (R-X4).
  void viewOnly(const char* key, const QJsonValue& value);

  template <typename Body>
  void object(const char* key, Body&& body) {
    open(key, false);
    body();
    close();
  }
  template <typename Body>
  void array(const char* key, Body&& body) {
    open(key, true);
    body();
    close();
  }

  // A named part of the bytes that the scope check can leave out of a
  // comparison (EditScope::markedParts).
  struct Mark final {
    const char* name;
    int start;
    int end;
  };
  template <typename Body>
  void marked(const char* name, Body&& body) {
    const int start = m_bytes.size();
    body();
    m_marks.push_back({name, start, m_bytes.size()});
  }
  const std::vector<Mark>& marks() const { return m_marks; }

  // The digested bytes written so far; a section is a range of them.
  const QByteArray& bytes() const { return m_bytes; }
  // The root object (View mode; empty in Digest mode).
  QJsonObject take();

private:
  struct Frame final {
    bool isArray;
    QString key;
    QJsonObject object;
    QJsonArray array;
  };

  void open(const char* key, bool isArray);
  void close();
  void tag(char kind, const char* key);
  void put(const char* key, const QJsonValue& value);
  void encode(const QJsonValue& value);
  void raw(const void* data, int size);

  Mode m_mode;
  QByteArray m_bytes;
  std::vector<Frame> m_frames;
  std::vector<Mark> m_marks;
};

// The SHA-256 of bytes as 64 lower-case hex characters.
QString sha256Hex(const QByteArray& bytes);
// The digest of snapshot bytes (SHA-256; this Qt has no faster BLAKE2) as 64
// lower-case hex characters: the one place the snapshot's hash is chosen.
QString snapshotDigest(const QByteArray& bytes);

}  // namespace Live
}  // namespace GroundzeroAutomation
