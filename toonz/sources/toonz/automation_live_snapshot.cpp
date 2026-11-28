#include "automation_live_snapshot.h"

#include <QCryptographicHash>

#include <cstring>

#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#endif

namespace GroundzeroAutomation {
namespace Live {

SnapshotWriter::SnapshotWriter(Mode mode) : m_mode(mode) {
  m_bytes.reserve(64 * 1024);
  m_frames.push_back({false, {}, {}, {}});
}

void SnapshotWriter::raw(const void* data, int size) {
  m_bytes.append(static_cast<const char*>(data), size);
}

// A tag byte and the key with its terminator: keys are literals without NUL,
// and every value kind has its own tag, so two different snapshots never
// write the same bytes.
void SnapshotWriter::tag(char kind, const char* key) {
  m_bytes.append(kind);
  if (key) m_bytes.append(key);
  m_bytes.append('\0');
}

void SnapshotWriter::put(const char* key, const QJsonValue& value) {
  Frame& frame = m_frames.back();
  if (frame.isArray)
    frame.array.append(value);
  else
    frame.object.insert(QLatin1String(key), value);
}

void SnapshotWriter::number(const char* key, double value) {
  tag('d', key);
  raw(&value, sizeof value);
  if (view()) put(key, value);
}

void SnapshotWriter::integer(const char* key, qint64 value) {
  tag('i', key);
  raw(&value, sizeof value);
  if (view()) put(key, double(value));
}

void SnapshotWriter::boolean(const char* key, bool value) {
  tag('b', key);
  m_bytes.append(value ? '\1' : '\0');
  if (view()) put(key, value);
}

void SnapshotWriter::string(const char* key, const QString& value) {
  tag('s', key);
  const qint32 size = value.size();
  raw(&size, sizeof size);
  raw(value.constData(), size * int(sizeof(QChar)));
  if (view()) put(key, value);
}

void SnapshotWriter::handle(const char* key, const void* member,
                            const QString& id) {
  tag('h', key);
  raw(&member, sizeof member);
  if (view()) put(key, id);
}

void SnapshotWriter::encode(const QJsonValue& value) {
  const char kind = char('0' + int(value.type()));
  m_bytes.append(kind);
  if (value.isDouble()) {
    const double number = value.toDouble();
    raw(&number, sizeof number);
  } else if (value.isString()) {
    const QString text = value.toString();
    const qint32 size  = text.size();
    raw(&size, sizeof size);
    raw(text.constData(), size * int(sizeof(QChar)));
  } else if (value.isBool()) {
    m_bytes.append(value.toBool() ? '\1' : '\0');
  } else if (value.isArray()) {
    const QJsonArray array = value.toArray();
    const qint32 size      = array.size();
    raw(&size, sizeof size);
    for (const QJsonValue& child : array) encode(child);
  } else if (value.isObject()) {
    const QJsonObject object = value.toObject();
    const qint32 size        = object.size();
    raw(&size, sizeof size);
    for (auto it = object.begin(); it != object.end(); ++it) {
      encode(it.key());
      encode(it.value());
    }
  }
}

void SnapshotWriter::json(const char* key, const QJsonValue& value) {
  tag('j', key);
  encode(value);
  if (view()) put(key, value);
}

void SnapshotWriter::opaque(const char* key, const QByteArray& value) {
  tag('y', key);
  const qint32 size = value.size();
  raw(&size, sizeof size);
  raw(value.constData(), size);
  if (view()) put(key, QJsonObject{{"bytes", size}});
}

void SnapshotWriter::viewOnly(const char* key, const QJsonValue& value) {
  if (view()) put(key, value);
}

void SnapshotWriter::open(const char* key, bool isArray) {
  tag(isArray ? 'A' : 'O', key);
  if (view())
    m_frames.push_back(
        {isArray, key ? QString::fromLatin1(key) : QString(), {}, {}});
}

void SnapshotWriter::close() {
  m_bytes.append('\x7f');
  if (!view()) return;
  Frame done = std::move(m_frames.back());
  m_frames.pop_back();
  const QJsonValue value =
      done.isArray ? QJsonValue(done.array) : QJsonValue(done.object);
  Frame& parent = m_frames.back();
  if (parent.isArray)
    parent.array.append(value);
  else
    parent.object.insert(done.key, value);
}

QJsonObject SnapshotWriter::take() {
  return std::move(m_frames.front().object);
}

namespace {

// Qt's own SHA-256 hashes about 150 MB/s; the system's uses the processor's
// SHA instructions where the platform has them. Both give the standard digest.
QByteArray sha256(const QByteArray& bytes) {
#ifdef __APPLE__
  unsigned char hash[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256(bytes.constData(), CC_LONG(bytes.size()), hash);
  return QByteArray(reinterpret_cast<const char*>(hash), sizeof hash);
#else
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
#endif
}

}  // namespace

QString sha256Hex(const QByteArray& bytes) {
  return QString::fromLatin1(sha256(bytes).toHex());
}

QString snapshotDigest(const QByteArray& bytes) { return sha256Hex(bytes); }

}  // namespace Live
}  // namespace GroundzeroAutomation
