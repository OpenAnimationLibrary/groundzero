#include "automation.h"
#include "automation_dispatch.h"
#include "automation_shared.h"
#include "automation_studio_write.h"

#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/studiopalette.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSysInfo>
#include <QTemporaryDir>

#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

class StudioRoot final {
public:
  explicit StudioRoot(Context& context)
      : m_context(context), m_saved(context.sharedRoots) {
    require(m_directory.isValid(), "A temporary studio root is available");
    m_root              = QFileInfo(m_directory.path()).canonicalFilePath();
    context.sharedRoots = {{"studio_palettes", {m_root, true}}};
  }
  ~StudioRoot() { m_context.sharedRoots = m_saved; }
  QString path() const { return m_root; }

private:
  Context& m_context;
  QMap<QString, SharedRootGrant> m_saved;
  QTemporaryDir m_directory;
  QString m_root;
};

QJsonObject createFolder(Dispatcher& dispatcher, const QString& name,
                         int operation) {
  return dispatcher.dispatch(
      {{"id", "studio-write-test"},
       {"method", "studio_palette.folder.create"},
       {"params",
        QJsonObject{{"operation_id", QString("studio-write-%1").arg(operation)},
                    {"root", "studio_palettes"},
                    {"parent", ""},
                    {"name", name}}}});
}

void writeLock(const QString& root, qint64 pid) {
  QFile lock(QDir(root).filePath(".groundzero.lock"));
  require(lock.open(QIODevice::WriteOnly), "The test can write a lock");
  lock.write(QJsonDocument(QJsonObject{{"host", QSysInfo::machineHostName()},
                                       {"pid", double(pid)}})
                 .toJson(QJsonDocument::Compact));
}

// D-LP-11: a lock of this host is reclaimed only when its process is gone.
void checkLocks(Context& context) {
  StudioRoot root(context);
  Dispatcher dispatcher(context);
  writeLock(root.path(), QCoreApplication::applicationPid());
  const QJsonObject held = createFolder(dispatcher, "Held", 1);
  require(held.value("error").toObject().value("code") == "locked",
          "A lock of a running process of this host is honoured");
  require(!QFileInfo::exists(QDir(root.path()).filePath("Held")),
          "A refused write creates nothing");
  writeLock(root.path(), 2147483000);
  const QJsonObject reclaimed = createFolder(dispatcher, "Reclaimed", 2);
  require(reclaimed.value("result").toObject().value("created").toBool(),
          "A lock of a dead process of this host is reclaimed");
  require(!QFileInfo::exists(QDir(root.path()).filePath(".groundzero.lock")),
          "The worker releases the lock it took");
}

QByteArray bytesOf(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "The test reads a written palette");
  return file.readAll();
}

// Probe P-1: the native studio palette writer is byte-deterministic for the
// same palette, and for the palette reloaded from its own bytes, so a plan's
// planned_file_revision holds at commit.
void checkDeterministicBytes() {
  QTemporaryDir directory;
  TPaletteP palette(new TPalette);
  for (int index = 0; index < 4; ++index) {
    const int id =
        palette->addStyle(new TSolidColorStyle(TPixel32(index, 2, 3, 255)));
    palette->getPage(0)->addStyle(id);
    palette->getStyle(id)->setName(L"Style é " + std::to_wstring(index));
  }
  rebindStudioPalette(*palette, "1700000000_1234567890123456789");
  const QString first = directory.filePath("first.tpl");
  const QString again = directory.filePath("again.tpl");
  writeStudioPaletteFile(first, *palette);
  writeStudioPaletteFile(again, *palette);
  require(bytesOf(first) == bytesOf(again),
          "The same palette serializes to the same bytes");
  TPaletteP reloaded(StudioPalette::load(TFilePath(first.toStdWString())));
  require(reloaded, "The written palette reloads");
  const QString round = directory.filePath("round.tpl");
  writeStudioPaletteFile(round, *reloaded);
  require(bytesOf(round) == bytesOf(first),
          "A reloaded palette serializes to the same bytes");
}

}  // namespace

void runAutomationStudioWriteTests(Context& context) {
  checkLocks(context);
  checkDeterministicBytes();
}

}  // namespace GroundzeroAutomation
