#include "tstuffsync.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QString>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// "Ünïcødé 動画": Latin-1 letters, a space and two characters outside Latin-1.
QString unicodeName() {
  QString name;
  name += QChar(0x00DC);
  name += QStringLiteral("n");
  name += QChar(0x00EF);
  name += QStringLiteral("c");
  name += QChar(0x00F8);
  name += QStringLiteral("d");
  name += QChar(0x00E9);
  name += QStringLiteral(" ");
  name += QChar(0x52D5);
  name += QChar(0x753B);
  return name;
}

void write(const QString& path, const QByteArray& content) {
  require(QDir().mkpath(QFileInfo(path).absolutePath()), "cannot make folder");
  QFile file(path);
  if (file.exists()) file.setPermissions(file.permissions() | QFileDevice::WriteOwner);
  require(file.open(QIODevice::WriteOnly) && file.write(content) == content.size(),
          "cannot write fixture file");
}

QByteArray read(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read fixture file");
  return file.readAll();
}

bool has(const QString& path) { return QFileInfo::exists(path); }

// A fixture: a template folder, the user's folder beside it, and a writer for
// the template that makes its files read-only the way an installed one is.
struct Fixture {
  QTemporaryDir temporary;
  QString root;
  QString templateDir;
  QString userDir;

  Fixture() {
    require(temporary.isValid(), "cannot create the fixture folder");
    root        = QDir(temporary.path()).filePath(unicodeName() + " stuff");
    templateDir = root + "/template";
    userDir     = root + "/GroundZero/stuff";
  }

  void put(const QString& relative, const QByteArray& content) {
    write(templateDir + "/" + relative, content);
    QFile::setPermissions(templateDir + "/" + relative,
                          QFileDevice::ReadOwner | QFileDevice::ReadGroup |
                              QFileDevice::ReadOther);
  }

  void drop(const QString& relative) {
    QFile::setPermissions(templateDir + "/" + relative,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    require(QFile::remove(templateDir + "/" + relative), "cannot drop file");
  }

  TStuffSync::Result run(const QString& id, int wait = 1000) {
    return TStuffSync::sync(templateDir, userDir, id, wait);
  }

  QString user(const QString& relative) const { return userDir + "/" + relative; }
};

void firstCopy() {
  Fixture f;
  f.put("config/current.txt", "strings v1");
  f.put("library/presets/a.txt", "preset a");
  f.put(".hidden", "hidden");
  QDir().mkpath(f.templateDir + "/projects/empty");

  const auto result = f.run("v1");
  require(result.ok, "the first copy failed");
  require(result.copied == 3, "the first copy did not count three files");
  require(read(f.user("config/current.txt")) == "strings v1", "file not copied");
  require(read(f.user(".hidden")) == "hidden", "hidden file not copied");
  require(QFileInfo(f.user("projects/empty")).isDir(), "empty folder not copied");
  require(QFileInfo(f.user("config/current.txt")).isWritable(),
          "a copy of a read-only template file must be writable");
  require(!has(f.userDir + ".incomplete"), "staging folder left behind");
  require(has(f.user(TStuffSync::stateFileName())), "no record of the copy");
  std::cout << "stuffsync: first copy, hidden files, empty folders, writable copies PASS"
            << std::endl;
}

void sameIdentifierDoesNothing() {
  Fixture f;
  f.put("a.txt", "one");
  require(f.run("v1").ok, "first copy failed");
  write(f.user("a.txt"), "mine");
  require(QFile::remove(f.user("a.txt")), "cannot delete");
  f.put("b.txt", "added without a new identifier");

  const auto result = f.run("v1");
  require(result.ok && result.copied == 0 && result.updated == 0,
          "the same identifier must change nothing");
  require(!has(f.user("a.txt")) && !has(f.user("b.txt")),
          "the same identifier restored or added a file");
  std::cout << "stuffsync: an unchanged identifier changes nothing PASS" << std::endl;
}

void updateKeepsUserWork() {
  Fixture f;
  f.put("config/current.txt", "strings v1");
  f.put("config/layout.ini", "layout v1");
  f.put("library/old.txt", "old v1");
  f.put("library/old-edited.txt", "old edited v1");
  f.put("library/deleted.txt", "deleted v1");
  require(f.run("v1").ok, "first copy failed");

  write(f.user("config/layout.ini"), "my layout");
  write(f.user("library/old-edited.txt"), "my edit");
  require(QFile::remove(f.user("library/deleted.txt")), "cannot delete");
  write(f.user("library/mine.txt"), "my preset");
  write(f.user("projects/sandbox/scene.tnz"), "my scene");

  f.put("config/current.txt", "strings v2");
  f.put("config/layout.ini", "layout v2");
  f.put("library/new.txt", "new v2");
  f.put("library/deleted.txt", "deleted v2");
  f.drop("library/old.txt");
  f.drop("library/old-edited.txt");

  const auto result = f.run("v2");
  require(result.ok, "the update failed");
  require(read(f.user("config/current.txt")) == "strings v2",
          "an unmodified template file was not updated");
  require(read(f.user("config/layout.ini")) == "my layout",
          "a file the user changed was overwritten");
  require(read(f.user("library/new.txt")) == "new v2", "a new file was not added");
  require(!has(f.user("library/deleted.txt")), "a file the user deleted came back");
  require(!has(f.user("library/old.txt")), "a retired unmodified file was kept");
  require(read(f.user("library/old-edited.txt")) == "my edit",
          "a retired file the user changed was removed");
  require(read(f.user("library/mine.txt")) == "my preset", "a user file was touched");
  require(read(f.user("projects/sandbox/scene.tnz")) == "my scene",
          "a project file was touched");
  require(result.updated == 1 && result.copied == 1 && result.removed == 1,
          "the update counted the wrong changes");

  // A file the user changed stays theirs through later versions too.
  f.put("config/layout.ini", "layout v3");
  require(f.run("v3").ok, "the next update failed");
  require(read(f.user("config/layout.ini")) == "my layout",
          "a changed file became template-owned in a later update");
  std::cout << "stuffsync: update keeps changed, created and deleted files PASS" << std::endl;
}

void downgradeFollowsTheTemplate() {
  Fixture f;
  f.put("a.txt", "a v1");
  require(f.run("v1").ok, "first copy failed");
  f.put("a.txt", "a v2");
  f.put("b.txt", "b v2");
  require(f.run("v2").ok, "update failed");
  write(f.user("mine.txt"), "mine");
  write(f.user("b.txt"), "my b");

  f.put("a.txt", "a v1");
  f.drop("b.txt");
  const auto result = f.run("v1b");
  require(result.ok, "the downgrade failed");
  require(read(f.user("a.txt")) == "a v1", "downgrade did not restore the template file");
  require(read(f.user("b.txt")) == "my b", "downgrade removed a changed file");
  require(read(f.user("mine.txt")) == "mine", "downgrade touched a user file");
  std::cout << "stuffsync: downgrade follows the template, keeps user files PASS" << std::endl;
}

void damagedRecordClaimsNothing() {
  Fixture f;
  f.put("a.txt", "a v1");
  f.put("b.txt", "b v1");
  require(f.run("v1").ok, "first copy failed");
  write(f.user("a.txt"), "my a");
  require(QFile::remove(f.user("b.txt")), "cannot delete");
  write(f.user(TStuffSync::stateFileName()), "{ not json");
  f.put("a.txt", "a v2");

  const auto result = f.run("v2");
  require(result.ok, "an update with a damaged record failed");
  require(read(f.user("a.txt")) == "my a", "a damaged record let a file be overwritten");
  require(read(f.user("b.txt")) == "b v1", "a missing template file was not restored");
  std::cout << "stuffsync: a damaged record overwrites nothing PASS" << std::endl;
}

void failuresAreReported() {
  Fixture f;
  auto result = f.run("v1");
  require(!result.ok && result.error.contains("is not a folder"),
          "a missing template was not refused");

  f.put("a.txt", "a");
  result = f.run(QString());
  require(!result.ok && result.error.contains("no identifier"),
          "an empty identifier was not refused");

  write(f.userDir, "a file where the folder belongs");
  result = f.run("v1");
  require(!result.ok && result.error.contains("not a folder"),
          "a file in place of the user folder was not refused");
  QFile::remove(f.userDir);

  QLockFile lock(f.userDir + ".lock");
  require(lock.tryLock(0), "cannot hold the lock");
  result = f.run("v1", 50);
  require(!result.ok && result.error.contains("another process"),
          "a held lock was not reported");
  lock.unlock();
  require(f.run("v1").ok, "the copy failed after the lock was released");
  std::cout << "stuffsync: refusals name what is wrong PASS" << std::endl;
}

void interruptedFirstCopyIsRedone() {
  Fixture f;
  f.put("a.txt", "a");
  write(f.userDir + ".incomplete/leftover.txt", "from a crashed run");

  const auto result = f.run("v1");
  require(result.ok && has(f.user("a.txt")), "the copy after a crash failed");
  require(!has(f.userDir + ".incomplete"), "a crashed run's staging folder stayed");
  std::cout << "stuffsync: a crashed first copy is redone PASS" << std::endl;
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication application(argc, argv);
  try {
    firstCopy();
    sameIdentifierDoesNothing();
    updateKeepsUserWork();
    downgradeFollowsTheTemplate();
    damagedRecordClaimsNothing();
    failuresAreReported();
    interruptedFirstCopyIsRedone();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  return 0;
}
