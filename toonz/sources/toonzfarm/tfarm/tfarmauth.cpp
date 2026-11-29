#include "tfarmauth.h"

#include <QFile>
#include <QMessageAuthenticationCode>
#include <QMutex>
#include <QMutexLocker>
#include <QRandomGenerator>

namespace {

const qint64 cMaxSecretFileSize = 4096;

const char cHowToMakeASecret[] =
    "Put one line in the file: a random secret of at least 32 characters, "
    "for example the output of `openssl rand -hex 32`, and make the file "
    "readable only by the account that runs the farm";

QMutex& processSecretMutex() {
  static QMutex mutex;
  return mutex;
}

QByteArray& processSecretStorage() {
  static QByteArray secret;
  return secret;
}

QByteArray randomHex(int byteCount) {
  QByteArray bytes;
  while (bytes.size() < byteCount) {
    const quint32 word = QRandomGenerator::system()->generate();
    bytes.append(reinterpret_cast<const char*>(&word), int(sizeof(word)));
  }
  bytes.truncate(byteCount);
  return bytes.toHex();
}

bool isHexDigit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

}  // namespace

//------------------------------------------------------------------------------

namespace TFarmAuth {

QString checkSecret(const QByteArray& secret) {
  if (secret.size() < cMinSecretLength)
    return "the farm secret is shorter than " +
           QString::number(cMinSecretLength) + " characters";
  if (secret.size() > cMaxSecretLength)
    return "the farm secret is longer than " +
           QString::number(cMaxSecretLength) + " characters";
  for (const char c : secret) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte >= 0x7f)
      return "the farm secret holds a space, a control character or a "
             "character that is not ASCII";
  }
  return QString();
}

//------------------------------------------------------------------------------

QString parseSecret(const QByteArray& fileContents, QByteArray& secret) {
  secret.clear();
  QByteArray found;
  const QList<QByteArray> lines = fileContents.split('\n');
  for (const QByteArray& rawLine : lines) {
    const QByteArray line = rawLine.trimmed();
    if (line.isEmpty() || line.startsWith('#')) continue;
    if (!found.isEmpty())
      return "the file holds more than one line that is not a comment";
    found = line;
  }
  if (found.isEmpty()) return "the file holds no secret";

  const QString reason = checkSecret(found);
  if (!reason.isEmpty()) return reason;
  secret = found;
  return QString();
}

//------------------------------------------------------------------------------

QString loadSecret(const TFilePath& file, QByteArray& secret) {
  secret.clear();
  const QString path   = QString::fromStdWString(file.getWideString());
  const QString prefix = "Unable to read the farm secret from '" + path + "': ";

  QFile secretFile(path);
  if (!secretFile.exists())
    return prefix + "the file does not exist. " + cHowToMakeASecret;
  if (!secretFile.open(QIODevice::ReadOnly))
    return prefix + secretFile.errorString();
  if (secretFile.size() > cMaxSecretFileSize)
    return prefix + "the file is larger than " +
           QString::number(cMaxSecretFileSize) + " bytes";

  const QString reason = parseSecret(secretFile.readAll(), secret);
  if (reason.isEmpty()) return QString();
  return prefix + reason + ". " + cHowToMakeASecret;
}

//------------------------------------------------------------------------------

TFilePath secretFilePath(const TFilePath& farmRoot) {
  return farmRoot + "config" + cSecretFileName;
}

//------------------------------------------------------------------------------

QByteArray generateSecret() { return randomHex(32); }

//------------------------------------------------------------------------------

void setProcessSecret(const QByteArray& secret) {
  QMutexLocker locker(&processSecretMutex());
  processSecretStorage() = secret;
}

//------------------------------------------------------------------------------

QByteArray processSecret() {
  QMutexLocker locker(&processSecretMutex());
  return processSecretStorage();
}

//------------------------------------------------------------------------------

QString takeSecretFromEnvironment() {
  const QByteArray secret = qgetenv(cEnvironmentVariable);
  qunsetenv(cEnvironmentVariable);
  if (secret.isEmpty())
    return QString("The farm secret is not in the environment variable ") +
           cEnvironmentVariable + ": a farm server hands it to the programs " +
           "it starts";

  const QString reason = checkSecret(secret);
  if (!reason.isEmpty())
    return QString("The environment variable ") + cEnvironmentVariable + ": " +
           reason;

  setProcessSecret(secret);
  return QString();
}

//------------------------------------------------------------------------------

QByteArray newNonce() { return randomHex(cNonceLength / 2); }

//------------------------------------------------------------------------------

bool isNonce(const QByteArray& nonce) {
  if (nonce.size() != cNonceLength) return false;
  for (const char c : nonce)
    if (!isHexDigit(c)) return false;
  return true;
}

//------------------------------------------------------------------------------

QByteArray proof(const QByteArray& secret, Role role,
                 const QByteArray& serverNonce, const QByteArray& clientNonce,
                 const QByteArray& payload) {
  // The nonces have a fixed length, so the fields cannot run into each other.
  QByteArray message(role == Role::Request ? "request" : "reply");
  message += '\n';
  message += serverNonce;
  message += '\n';
  message += clientNonce;
  message += '\n';
  message += payload;
  return QMessageAuthenticationCode::hash(message, secret,
                                          QCryptographicHash::Sha256)
      .toHex();
}

//------------------------------------------------------------------------------

bool sameProof(const QByteArray& a, const QByteArray& b) {
  if (a.size() != b.size()) return false;
  unsigned char difference = 0;
  for (int i = 0; i < a.size(); ++i)
    difference |= static_cast<unsigned char>(a[i] ^ b[i]);
  return difference == 0;
}

}  // namespace TFarmAuth
