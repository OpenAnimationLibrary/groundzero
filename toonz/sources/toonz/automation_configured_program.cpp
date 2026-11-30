#include "automation_configured_program.h"

#include "automation_helper_launch.h"
#include "automation_sandbox.h"
#include "automation_shared_parse.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

#include <algorithm>
#include <iostream>

#ifndef _WIN32
#include <sys/stat.h>
#endif
#ifdef __APPLE__
#include <Security/Security.h>
#include <sys/xattr.h>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr int PollMs     = 20;
constexpr int StopWaitMs = 3000;

QString executableFile(const QString& name) {
#ifdef _WIN32
  return name + ".exe";
#else
  return name;
#endif
}

struct EntryStatus final {
  bool exists     = false;
  bool regular    = false;
  bool directory  = false;
  bool executable = false;
  bool shared     = false;  // writable by group or others
  qint64 size     = 0;
  quint64 inode   = 0;
  qint64 mtimeMs  = 0;
};

EntryStatus entryStatus(const QString& path) {
  EntryStatus result;
#ifdef _WIN32
  const QFileInfo info(path);
  result.exists     = info.exists() || info.isSymLink();
  result.regular    = info.isFile() && !info.isSymLink();
  result.directory  = info.isDir() && !info.isSymLink();
  result.executable = info.isExecutable();
  result.size       = info.size();
  result.mtimeMs    = info.lastModified().toMSecsSinceEpoch();
#else
  struct stat status{};
  if (::lstat(QFile::encodeName(path).constData(), &status) != 0)
    return result;
  result.exists     = true;
  result.regular    = S_ISREG(status.st_mode);
  result.directory  = S_ISDIR(status.st_mode);
  result.executable = (status.st_mode & S_IXUSR) != 0;
  result.shared     = (status.st_mode & (S_IWGRP | S_IWOTH)) != 0;
  result.size       = qint64(status.st_size);
  result.inode      = quint64(status.st_ino);
#ifdef __APPLE__
  result.mtimeMs = qint64(status.st_mtimespec.tv_sec) * 1000 +
                   status.st_mtimespec.tv_nsec / 1000000;
#else
  result.mtimeMs =
      qint64(status.st_mtim.tv_sec) * 1000 + status.st_mtim.tv_nsec / 1000000;
#endif
#endif
  return result;
}

// R-PROG-5: a file carrying the attribute Gatekeeper reads before it lets a
// downloaded program run; probe P-AU-5 saw a headless start block on it.
bool quarantined(const QString& path) {
#ifdef __APPLE__
  return ::getxattr(QFile::encodeName(path).constData(), "com.apple.quarantine",
                    nullptr, 0, 0, XATTR_NOFOLLOW) >= 0;
#else
  Q_UNUSED(path);
  return false;
#endif
}

// A Mach-O program whose embedded signature does not verify: the system would
// kill it at its first page fault. Checked statically, without running it;
// a file that is not Mach-O (a script) or carries no signature has none to
// break.
bool brokenSignature(const QString& path) {
#ifdef __APPLE__
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return true;
  const QByteArray magic = file.read(4);
  static const QList<QByteArray> machO{
      QByteArray::fromHex("cffaedfe"), QByteArray::fromHex("cefaedfe"),
      QByteArray::fromHex("cafebabe"), QByteArray::fromHex("bebafeca")};
  if (!machO.contains(magic)) return false;
  const QByteArray encoded = QFile::encodeName(path);
  CFURLRef url             = CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(encoded.constData()),
      encoded.size(), false);
  if (!url) return true;
  SecStaticCodeRef code = nullptr;
  OSStatus status = SecStaticCodeCreateWithPath(url, kSecCSDefaultFlags, &code);
  CFRelease(url);
  if (status == errSecSuccess) {
    status = SecStaticCodeCheckValidity(code, kSecCSDefaultFlags, nullptr);
    CFRelease(code);
  }
  return status != errSecSuccess && status != errSecCSUnsigned;
#else
  Q_UNUSED(path);
  return false;
#endif
}

QString hashFile(const QString& path) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
  return QString::fromLatin1(hash.result().toHex());
}

// The first rule an entry of the tree breaks, or empty.
QString entryFailure(const QString& path, const EntryStatus& status,
                     bool directory) {
  if (!status.exists) return "missing";
  if (directory ? !status.directory : !status.regular) return "tool_layout";
  if (status.shared) return "tool_permissions";
  if (quarantined(path)) return "quarantined";
  return {};
}

struct Scan final {
  QVector<PinnedFile> executables;
  QVector<PinnedFile> resources;
  qint64 resourceBytes = 0;
  QString failure;
};

const PinnedFile* findPinned(const QVector<PinnedFile>& files,
                             const QString& path) {
  for (const PinnedFile& file : files)
    if (file.path == path) return &file;
  return nullptr;
}

// A file's pin: the earlier pin while size, inode and time are unchanged,
// else a fresh hash.
PinnedFile pinFile(const QString& directory, const QString& path,
                   const EntryStatus& status, const PinnedFile* earlier) {
  PinnedFile file;
  file.path    = path;
  file.size    = status.size;
  file.inode   = status.inode;
  file.mtimeMs = status.mtimeMs;
  if (earlier && earlier->size == status.size &&
      earlier->inode == status.inode && earlier->mtimeMs == status.mtimeMs)
    file.sha256 = earlier->sha256;
  else
    file.sha256 = hashFile(QDir(directory).filePath(path));
  return file;
}

void scanResources(const QString& directory, const ToolTree* earlier,
                   Scan& scan) {
  const QString root = QDir(directory).filePath("res");
  QString failure    = entryFailure(root, entryStatus(root), true);
  if (!failure.isEmpty()) {
    scan.failure = failure;
    return;
  }
  QStringList paths;
  QDirIterator walk(root,
                    QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                        QDir::System,
                    QDirIterator::Subdirectories);
  while (walk.hasNext() && paths.size() <= 2 * ToolResourceFiles)
    paths.append(QDir(directory).relativeFilePath(walk.next()));
  std::sort(paths.begin(), paths.end());
  for (const QString& path : paths) {
    const QString absolute    = QDir(directory).filePath(path);
    const EntryStatus status  = entryStatus(absolute);
    const bool folder         = status.directory;
    failure = entryFailure(absolute, status, folder);
    if (!failure.isEmpty()) {
      scan.failure = failure;
      return;
    }
    if (folder) continue;
    scan.resourceBytes += status.size;
    if (scan.resources.size() >= ToolResourceFiles ||
        scan.resourceBytes > ToolResourceBytes) {
      scan.failure = "tool_layout";
      return;
    }
    scan.resources.append(pinFile(
        directory, path, status,
        earlier ? findPinned(earlier->resources, path) : nullptr));
  }
}

// The first rule an executable of the tree breaks, or empty; nothing is hashed.
QString executableFailure(const QString& directory, const QString& name) {
  const QString absolute   = QDir(directory).filePath(executableFile(name));
  const EntryStatus status = entryStatus(absolute);
  QString failure          = entryFailure(absolute, status, false);
  if (failure.isEmpty() && !status.executable) failure = "tool_permissions";
  if (failure.isEmpty() && brokenSignature(absolute)) failure = "invalid_signature";
  return failure;
}

Scan scanTree(const ToolTreeSpec& spec, const QString& directory,
              const ToolTree* earlier) {
  Scan scan;
  const QFileInfo folder(directory);
  if (folder.isSymLink() || folder.canonicalFilePath() != directory) {
    scan.failure = folder.exists() ? "tool_layout" : "missing";
    return scan;
  }
  scan.failure = entryFailure(directory, entryStatus(directory), true);
  for (const QString& name : spec.executables) {
    if (!scan.failure.isEmpty()) return scan;
    const QString path       = executableFile(name);
    const QString absolute   = QDir(directory).filePath(path);
    const EntryStatus status = entryStatus(absolute);
    scan.failure             = executableFailure(directory, name);
    if (scan.failure.isEmpty())
      scan.executables.append(pinFile(
          directory, path, status,
          earlier ? findPinned(earlier->executables, path) : nullptr));
  }
  if (scan.failure.isEmpty() && spec.resources)
    scanResources(directory, earlier, scan);
  return scan;
}

QString resourcesDigest(const QVector<PinnedFile>& resources) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  for (const PinnedFile& file : resources)
    hash.addData(QString("%1\t%2\t%3\n")
                     .arg(file.path)
                     .arg(file.size)
                     .arg(file.sha256)
                     .toUtf8());
  return QString::fromLatin1(hash.result().toHex());
}

bool sameContent(const QVector<PinnedFile>& first,
                 const QVector<PinnedFile>& second) {
  if (first.size() != second.size()) return false;
  for (int index = 0; index < first.size(); ++index)
    if (first[index].path != second[index].path ||
        first[index].sha256 != second[index].sha256 ||
        first[index].sha256.isEmpty())
      return false;
  return true;
}

}  // namespace

const PinnedFile* ToolTree::executable(const QString& name) const {
  return findPinned(executables, executableFile(name));
}

QString ToolTree::executablePath(const QString& name) const {
  return QDir(directory).filePath(executableFile(name));
}

QString toolTreeRuleFailure(const ToolTreeSpec& spec, const QString& directory) {
  const QFileInfo folder(directory);
  if (folder.isSymLink() || folder.canonicalFilePath() != directory)
    return folder.exists() ? "tool_layout" : "missing";
  QString failure = entryFailure(directory, entryStatus(directory), true);
  for (const QString& name : spec.executables) {
    if (!failure.isEmpty()) break;
    failure = executableFailure(directory, name);
  }
  return failure;
}

ToolTree pinToolTree(const ToolTreeSpec& spec, const QString& directory,
                     const QHash<QString, QString>& expected) {
  ToolTree tree;
  tree.directory = directory;
  Scan scan      = scanTree(spec, directory, nullptr);
  tree.executables   = scan.executables;
  tree.resources     = scan.resources;
  tree.resourceBytes = scan.resourceBytes;
  if (spec.resources && scan.failure.isEmpty())
    tree.resourcesDigest = resourcesDigest(scan.resources);
  tree.failure = scan.failure;
  for (const PinnedFile& file : tree.executables)
    if (file.sha256.isEmpty() && tree.failure.isEmpty())
      tree.failure = "missing";
  if (!tree.failure.isEmpty()) return tree;
  for (auto entry = expected.cbegin(); entry != expected.cend(); ++entry) {
    const PinnedFile* file = tree.executable(entry.key());
    const QString actual =
        entry.key() == "res" ? tree.resourcesDigest
                             : (file ? file->sha256 : QString());
    if (actual != entry.value()) tree.failure = "hash_mismatch";
  }
  return tree;
}

QString recheckToolTree(const ToolTreeSpec& spec, ToolTree& tree) {
  if (tree.failure == "changed" || tree.failure == "hash_mismatch")
    return tree.failure;
  const Scan scan = scanTree(spec, tree.directory, &tree);
  if (scan.failure == "missing" ||
      (scan.failure.isEmpty() &&
       (!sameContent(scan.executables, tree.executables) ||
        !sameContent(scan.resources, tree.resources)))) {
    tree.failure = "changed";
    return tree.failure;
  }
  tree.failure = scan.failure;
  if (!scan.failure.isEmpty()) return scan.failure;
  tree.executables = scan.executables;
  tree.resources   = scan.resources;
  return {};
}

QHash<QString, QString> parseToolDigests(const QString& option,
                                         const QString& value,
                                         const QStringList& names) {
  static const QRegularExpression hex("^[0-9a-f]{64}$");
  QHash<QString, QString> digests;
  for (const QString& entry : value.split(',')) {
    const int separator = entry.indexOf('=');
    const QString name  = entry.left(separator);
    const QString digest = entry.mid(separator + 1);
    if (separator <= 0 || !names.contains(name) || digests.contains(name) ||
        !hex.match(digest).hasMatch())
      throw Error("invalid_argument",
                  option + " takes NAME=HEX pairs separated by commas, each "
                           "name once from " +
                      names.join(", ") +
                      ", each HEX 64 lowercase hexadecimal digits.",
                  {{"option", option}});
    digests.insert(name, digest);
  }
  return digests;
}

QString configuredProgramHint(const QString& reason) {
  static const QHash<QString, QString> hints{
      {"not_configured",
       "Start the server with the launch option naming the program's "
       "directory."},
      {"missing", "Put the program back in its configured directory."},
      {"tool_layout",
       "Keep only regular files and directories in the tool directory, no "
       "links, within 4096 resource files and 1 GiB."},
      {"tool_permissions",
       "Make the files executable by you and writable by no one else (chmod "
       "go-w)."},
      {"invalid_signature",
       "Reinstall the program from a trusted source: its code signature does "
       "not verify."},
      {"quarantined",
       "Remove the quarantine attribute (xattr -d com.apple.quarantine FILE) "
       "or install the program from a trusted source; the worker never "
       "starts a quarantined program."},
      {"hash_mismatch",
       "The program differs from the expected SHA-256 given at launch; "
       "install the expected build or correct the digest."},
      {"changed",
       "A configured program changed after the worker pinned it; start a new "
       "worker."},
      {"unsupported_containment",
       "Start the worker through the MCP adapter, which contains the "
       "processes it starts."},
      {"unqualified_version",
       "Install a qualified version of the program."},
      {"decoder_missing",
       "Use an FFmpeg build that has this container's demuxer and decoder."},
      {"recognizer_missing",
       "Use a Rhubarb whose res/ directory holds the pocketsphinx models "
       "(res/sphinx), or ask for the phonetic recognizer."},
      {"probe_failed",
       "The program did not answer its version check; run it from a shell "
       "to see why."}};
  return hints.value(reason);
}

ProgramProcess::ProgramProcess(const ProgramRun& run)
    : m_process(std::make_unique<QProcess>()), m_run(run) {
  if (quarantined(run.program))
    throw Error(run.refusalCode.isEmpty() ? QString("internal_error")
                                          : run.refusalCode,
                QFileInfo(run.program).fileName() +
                    " carries the quarantine attribute. " +
                    configuredProgramHint("quarantined"),
                {{"reason", "quarantined"},
                 {"program", QFileInfo(run.program).fileName()}});
  const HelperPolicy& policy = helperPolicy(run.kind);
  const auto bound = [&run](qint64 asked, qint64 limit, const char* name) {
    if (asked < 0) return limit;
    if (limit >= 0 && asked > limit)
      throw Error("internal_error",
                  "A configured program run asks for more than its policy.",
                  {{"kind", run.kind}, {"bound", name}});
    return asked;
  };
  m_run.deadlineMs  = int(bound(run.deadlineMs, policy.deadlineMs, "deadline"));
  m_run.memoryBytes = bound(run.memoryBytes, policy.memoryBytes, "memory");
  m_run.stdoutBytes = bound(run.stdoutBytes, policy.outputBytes, "stdout");
  m_run.stderrBytes = bound(run.stderrBytes, policy.outputBytes, "stderr");
  HelperLaunch launch;
  launch.kind             = run.kind;
  launch.program          = run.program;
  launch.arguments        = run.arguments;
  launch.stagingDirectory = run.directory;
  launch.standardError    = true;
  m_timer.start();
  startHelper(*m_process, launch);
}

ProgramProcess::~ProgramProcess() { stop(); }

bool ProgramProcess::outputFilesWithinBounds() const {
  for (const auto& file : m_run.outputFiles)
    if (QFileInfo(QDir(m_run.directory).filePath(file.first)).size() >
        file.second)
      return false;
  return true;
}

void ProgramProcess::finished() {
  m_ended = true;
  m_process->waitForFinished(0);
  m_stdout += m_process->readAllStandardOutput();
  m_stderr += m_process->readAllStandardError();
  m_exitCode = m_process->exitCode();
  if (m_process->error() == QProcess::FailedToStart ||
      m_process->exitStatus() == QProcess::CrashExit)
    m_cause = "crashed";
  else if (m_stdout.size() > m_run.stdoutBytes ||
           m_stderr.size() > m_run.stderrBytes || !outputFilesWithinBounds())
    m_cause = "output_limit";
  else if (m_exitCode == SandboxFailedExit &&
           m_stderr.contains(SandboxFailureMarker))
    m_cause = SandboxFailedCause;
  else if (m_exitCode != 0)
    m_cause = "exit_status";
#ifdef _WIN32
  // A crash or a failed start on Windows leaves no signal. The status the
  // process ended with (0xC0000135 a missing DLL, 0xC0000142 a DLL that did
  // not initialize) or the system's reason for not starting it is the only
  // account of why, and a probe's verdict keeps neither.
  if (m_cause == "crashed")
    std::cerr << "automation-program-status: "
              << QFileInfo(m_run.program).fileName().toStdString()
              << " ended with status 0x"
              << QString::number(quint32(m_exitCode), 16).toStdString() << ": "
              << m_process->errorString().toStdString() << "\n";
#endif
}

bool ProgramProcess::breach(const QString& cause) {
  m_cause = cause;
  stop();
  return false;
}

bool ProgramProcess::poll() {
  if (m_ended) return false;
  m_stdout += m_process->readAllStandardOutput();
  m_stderr += m_process->readAllStandardError();
  const qint64 pid = m_process->processId();
  const qint64 memory = pid > 0 ? processMemoryBytes(pid) : -1;
  m_peakMemory        = std::max(m_peakMemory, memory);
  if (m_process->state() == QProcess::NotRunning) {
    finished();
    return false;
  }
  if (m_stdout.size() > m_run.stdoutBytes ||
      m_stderr.size() > m_run.stderrBytes || !outputFilesWithinBounds())
    return breach("output_limit");
  if (m_timer.elapsed() > m_run.deadlineMs) return breach("timeout");
  if (m_run.memoryBytes > 0 && memory > m_run.memoryBytes)
    return breach("memory");
  return true;
}

void ProgramProcess::waitMs(int milliseconds) {
  // Waiting reads the pipes, so a talkative program never blocks on them.
  if (!m_ended) m_process->waitForFinished(milliseconds);
}

bool ProgramProcess::stop() {
  if (m_ended) return true;
  m_ended  = true;
  m_forced = true;
  m_process->kill();
  const bool exited = m_process->waitForFinished(StopWaitMs);
  m_exitCode        = m_process->exitCode();
  return exited;
}

ProgramResult runProgram(const ProgramRun& run) {
  ProgramProcess process(run);
  while (process.poll()) process.waitMs(PollMs);
  ProgramResult result;
  result.cause          = process.cause();
  result.exitCode       = process.exitCode();
  result.standardOutput = process.standardOutput();
  result.standardError  = process.standardError();
  result.elapsedMs      = process.elapsedMs();
  // A probe's verdict is one word (probe_failed); the worker's log keeps how
  // the program ended and the first line it wrote to standard error, the only
  // account of why on a machine nobody watches. A crash on Windows is
  // already reported by finished().
#ifdef _WIN32
  const bool reported = result.cause == "crashed";
#else
  const bool reported = false;
#endif
  if (!result.cause.isEmpty() && !reported) {
    QString line = QString::fromUtf8(result.standardError.left(4096))
                       .section('\n', 0, 0)
                       .trimmed()
                       .left(200);
    for (QChar& character : line)
      if (character.unicode() < 0x20) character = QLatin1Char('?');
    std::cerr << "automation-program-status: "
              << QFileInfo(run.program).fileName().toStdString()
              << " ended with " << result.cause.toStdString() << " (exit "
              << result.exitCode << ")"
              << (line.isEmpty() ? std::string()
                                 : ": " + line.toStdString())
              << "\n";
  }
  return result;
}

}  // namespace GroundzeroAutomation
