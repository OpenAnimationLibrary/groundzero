#include "tstuffsync.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMap>
#include <QSaveFile>
#include <QStringList>

namespace {

const int StateSchema  = 1;
const int LockStaleMs  = 120000;
const qint64 ChunkSize = 1 << 20;

// What the last sync installed: the identifier of the template and, for each
// template file, the digest it had when it was written to the user's folder.
struct State {
  QString templateId;
  QMap<QString, QString> files;
};

// The template's folders and files, by path relative to its root, in order.
struct Listing {
  QStringList folders;
  QStringList files;
};

TStuffSync::Result failure(const QString &message) {
  TStuffSync::Result result;
  result.error = message;
  return result;
}

QString join(const QString &root, const QString &relative) {
  return root + "/" + relative;
}

// SHA-256 of a file as lowercase hexadecimal; empty when it cannot be read.
QString fileDigest(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return QString();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!file.atEnd()) hash.addData(file.read(ChunkSize));
  if (file.error() != QFileDevice::NoError) return QString();
  return QString::fromLatin1(hash.result().toHex());
}

State readState(const QString &userDir) {
  State state;
  QFile file(join(userDir, TStuffSync::stateFileName()));
  if (!file.open(QIODevice::ReadOnly)) return state;
  const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
  if (root.value("schema").toInt() != StateSchema) return state;
  state.templateId        = root.value("template_id").toString();
  const QJsonObject files = root.value("files").toObject();
  for (auto it = files.constBegin(); it != files.constEnd(); ++it)
    state.files.insert(it.key(), it.value().toString());
  return state;
}

bool writeState(const QString &userDir, const State &state) {
  QJsonObject files;
  for (auto it = state.files.constBegin(); it != state.files.constEnd(); ++it)
    files.insert(it.key(), it.value());
  const QJsonObject root{{"schema", StateSchema},
                         {"template_id", state.templateId},
                         {"files", files}};
  QSaveFile file(join(userDir, TStuffSync::stateFileName()));
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
  return file.commit();
}

// Every regular file and folder below the template root. Links are skipped: a
// template has none, and following one could leave it.
Listing listTemplate(const QString &templateDir) {
  Listing listing;
  const QDir root(templateDir);
  QDirIterator entries(
      templateDir, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
      QDirIterator::Subdirectories);
  while (entries.hasNext()) {
    entries.next();
    const QFileInfo info = entries.fileInfo();
    if (info.isSymLink()) continue;
    const QString relative = root.relativeFilePath(info.filePath());
    if (info.isDir())
      listing.folders.append(relative);
    else if (info.isFile())
      listing.files.append(relative);
  }
  listing.folders.sort();
  listing.files.sort();
  return listing;
}

bool makeFolders(const QString &root, const QStringList &folders) {
  if (!QDir().mkpath(root)) return false;
  for (const QString &folder : folders)
    if (!QDir().mkpath(join(root, folder))) return false;
  return true;
}

// Copy one template file to `target` through a temporary file in the same
// folder, so a reader never sees half a file. The copy is writable by its
// owner whatever the template's mode: a template is installed read-only. The
// digest of what was written is returned in `digest`.
bool copyTemplateFile(const QString &source, const QString &target,
                      QString &digest) {
  QFile in(source);
  if (!in.open(QIODevice::ReadOnly)) return false;
  QSaveFile out(target);
  if (!out.open(QIODevice::WriteOnly)) return false;
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!in.atEnd()) {
    const QByteArray chunk = in.read(ChunkSize);
    if (chunk.isEmpty()) break;
    hash.addData(chunk);
    if (out.write(chunk) != chunk.size()) return false;
  }
  if (in.error() != QFileDevice::NoError || !out.commit()) return false;
  digest = QString::fromLatin1(hash.result().toHex());
  return QFile::setPermissions(
      target, QFile::permissions(source) | QFileDevice::ReadOwner |
                  QFileDevice::WriteOwner);
}

// First copy: build the whole folder beside its final place, then rename it,
// so a failed copy leaves nothing a later run takes for finished.
TStuffSync::Result seed(const QString &templateDir, const QString &userDir,
                        const QString &templateId) {
  const QString staging = userDir + ".incomplete";
  QDir(staging).removeRecursively();
  const Listing listing = listTemplate(templateDir);
  State state;
  state.templateId = templateId;
  QString failed   = staging;
  bool whole       = makeFolders(staging, listing.folders);
  for (int i = 0; whole && i < listing.files.size(); ++i) {
    QString digest;
    const QString &relative = listing.files[i];
    whole = copyTemplateFile(join(templateDir, relative),
                             join(staging, relative), digest);
    if (whole)
      state.files.insert(relative, digest);
    else
      failed = join(templateDir, relative);
  }
  if (!whole || !writeState(staging, state) || !QDir().rename(staging, userDir)) {
    QDir(staging).removeRecursively();
    return failure("could not copy " + failed + " into " + userDir);
  }
  TStuffSync::Result result;
  result.ok     = true;
  result.copied = int(listing.files.size());
  return result;
}

// One pass over an existing user folder: decides, for each file the new
// template has and each file the old one had, whether the sync may touch it.
class Update {
public:
  Update(const QString &templateDir, const QString &userDir,
         const State &previous)
      : m_template(templateDir), m_user(userDir), m_previous(previous) {}

  State next;
  TStuffSync::Result result;
  // The first path that could not be written or removed.
  QString failed;

  void apply(const QString &relative, const QString &templateDigest) {
    const QString target = join(m_user, relative);
    const QString before = m_previous.files.value(relative);
    const QFileInfo info(target);
    if (!info.exists() && !info.isSymLink()) return missing(relative, before);
    if (!info.isFile() || info.isSymLink()) return keep(relative, before);
    const QString current = fileDigest(target);
    if (current == templateDigest) {
      next.files.insert(relative, templateDigest);
    } else if (!before.isEmpty() && current == before) {
      ++result.updated;
      install(relative);
    } else {
      keep(relative, before);
    }
  }

  // A file of the previous template that the new one no longer has: removed
  // only while it is still the file that was installed.
  void retire(const QString &relative) {
    const QString target = join(m_user, relative);
    const QFileInfo info(target);
    if (!info.isFile() || info.isSymLink() ||
        fileDigest(target) != m_previous.files.value(relative))
      return;
    if (QFile::remove(target))
      ++result.removed;
    else
      note(target);
  }

private:
  // Not there: new in this template, or deleted by the user, who keeps the
  // deletion.
  void missing(const QString &relative, const QString &before) {
    if (!before.isEmpty()) return keep(relative, before);
    ++result.copied;
    install(relative);
  }

  // The user's own file or folder stays. What the last sync installed stays on
  // record, so the file keeps counting as changed.
  void keep(const QString &relative, const QString &before) {
    ++result.kept;
    if (!before.isEmpty()) next.files.insert(relative, before);
  }

  void install(const QString &relative) {
    QString digest;
    const QString target = join(m_user, relative);
    if (QDir().mkpath(QFileInfo(target).absolutePath()) &&
        copyTemplateFile(join(m_template, relative), target, digest))
      next.files.insert(relative, digest);
    else
      note(target);
  }

  void note(const QString &path) {
    if (failed.isEmpty()) failed = path;
  }

  QString m_template;
  QString m_user;
  State m_previous;
};

TStuffSync::Result update(const QString &templateDir, const QString &userDir,
                          const QString &templateId, const State &previous) {
  const Listing listing = listTemplate(templateDir);
  QMap<QString, QString> digests;
  for (const QString &relative : listing.files) {
    const QString digest = fileDigest(join(templateDir, relative));
    if (digest.isEmpty())
      return failure("could not read " + join(templateDir, relative));
    digests.insert(relative, digest);
  }
  if (!makeFolders(userDir, listing.folders))
    return failure("could not create the folders of " + userDir);
  Update pass(templateDir, userDir, previous);
  for (const QString &relative : listing.files)
    pass.apply(relative, digests.value(relative));
  for (auto it = previous.files.constBegin(); it != previous.files.constEnd();
       ++it)
    if (!digests.contains(it.key())) pass.retire(it.key());
  // A failed pass keeps the old identifier, so the next run tries again.
  pass.next.templateId =
      pass.failed.isEmpty() ? templateId : previous.templateId;
  const bool written = writeState(userDir, pass.next);
  if (!pass.failed.isEmpty())
    return failure("could not update " + pass.failed);
  if (!written)
    return failure("could not write " +
                   join(userDir, TStuffSync::stateFileName()));
  pass.result.ok = true;
  return pass.result;
}

}  // namespace

QString TStuffSync::stateFileName() {
  return QStringLiteral(".stuff-template.json");
}

TStuffSync::Result TStuffSync::sync(const QString &templateDir,
                                    const QString &userDir,
                                    const QString &templateId,
                                    int lockWaitMs) {
  if (templateId.isEmpty())
    return failure("the stuff template " + templateDir + " has no identifier");
  if (!QFileInfo(templateDir).isDir())
    return failure("the stuff template " + templateDir + " is not a folder");
  if (QFileInfo::exists(userDir) && !QFileInfo(userDir).isDir())
    return failure(userDir + " exists and is not a folder");
  const QString parent = QFileInfo(userDir).absolutePath();
  if (!QDir().mkpath(parent)) return failure("could not create " + parent);
  QLockFile lock(userDir + ".lock");
  lock.setStaleLockTime(LockStaleMs);
  if (!lock.tryLock(lockWaitMs))
    return failure("another process is preparing " + userDir);
  if (!QFileInfo::exists(userDir)) return seed(templateDir, userDir, templateId);
  const State previous = readState(userDir);
  if (previous.templateId == templateId) {
    Result current;
    current.ok = true;
    return current;
  }
  return update(templateDir, userDir, templateId, previous);
}
