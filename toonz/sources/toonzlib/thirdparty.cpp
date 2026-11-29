#include "thirdparty.h"

// TnzLib includes
#include "toonz/preferences.h"

// TnzCore includes
#include "tsystem.h"
#include "texception.h"
#include "tmsgcore.h"

// QT includes
#include <QCoreApplication>
#include <QDebug>
#include <QEventLoop>
#include <QFileInfo>
#include <QTimer>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QMutex>

#include <limits>
#include <utility>

namespace ThirdParty {

//=============================================================================
// Program launcher
//-----------------------------------------------------------------------------

namespace {

QMutex &launcherMutex() {
  static QMutex mutex;
  return mutex;
}

ProgramLauncher &launcherSlot() {
  static ProgramLauncher launcher;
  return launcher;
}

// A protocol input such as "pipe:0" or "http://host/x" names no file. Windows
// drive letters have one character, so "C:/x" is a path.
bool isProtocolUrl(const QString &value) {
  const int colon = value.indexOf(':');
  if (colon < 2) return false;
  for (int index = 0; index < colon; ++index) {
    const QChar character = value.at(index);
    if (!character.isLetterOrNumber() && character != '+' &&
        character != '-' && character != '.')
      return false;
  }
  return true;
}

// Only an absolute path is an access: the caller's own paths are absolute,
// and a relative one would name the working directory.
bool isPathArgument(const QString &value) {
  return QDir::isAbsolutePath(value) && !isProtocolUrl(value);
}

void addInput(ProgramAccess &access, const QString &value) {
  if (!isPathArgument(value)) return;
  const QFileInfo info(value);
  if (info.isFile())
    access.readFiles.append(info.absoluteFilePath());
  else if (!info.exists() && info.dir().exists())
    // A numbered sequence (frame%06d.png) is named by its folder.
    access.readDirectories.append(info.absolutePath());
}

void addOutput(ProgramAccess &access, const QString &value) {
  if (!isPathArgument(value)) return;
  const QFileInfo info(value);
  if (!info.isDir() && info.dir().exists())
    access.writeDirectories.append(info.absolutePath());
}

// The one place this library starts a program.
void startProgram(QProcess &process, Program program, const QString &executable,
                  const QStringList &arguments) {
  ProgramLauncher launcher;
  {
    QMutexLocker lock(&launcherMutex());
    launcher = launcherSlot();
  }
  if (!launcher) {
    process.start(executable, arguments);
    return;
  }
  ProgramStart start;
  start.program    = program;
  start.executable = executable;
  start.arguments  = arguments;
  start.access     = programAccess(program, arguments);
  launcher(process, start);
}

}  // namespace

void setProgramLauncher(ProgramLauncher launcher) {
  QMutexLocker lock(&launcherMutex());
  launcherSlot() = std::move(launcher);
}

ProgramAccess programAccess(Program program, const QStringList &arguments) {
  ProgramAccess access;
  if ((program != Program::FFmpeg && program != Program::FFprobe) ||
      arguments.isEmpty())
    return access;
  int lastInput = -1;
  for (int index = 0; index + 1 < arguments.size(); ++index) {
    if (arguments[index] != "-i") continue;
    addInput(access, arguments[index + 1]);
    lastInput = index + 1;
  }
  const int last = arguments.size() - 1;
  if (last != lastInput) {
    // FFmpeg ends with its output; FFprobe's input is its last argument.
    if (program == Program::FFmpeg)
      addOutput(access, arguments[last]);
    else
      addInput(access, arguments[last]);
  }
  access.readFiles.removeDuplicates();
  access.readDirectories.removeDuplicates();
  access.writeDirectories.removeDuplicates();
  return access;
}

//-----------------------------------------------------------------------------

void initialize() {
  // Auto detect FFmpeg
  if (!ThirdParty::checkFFmpeg()) {
    QString path = ThirdParty::autodetectFFmpeg();
    if (!path.isEmpty()) ThirdParty::setFFmpegDir(path);
  }

  if (!ThirdParty::checkPdfRenderer()) {
    QString path = ThirdParty::autodetectPdfRenderer();
    if (!path.isEmpty()) ThirdParty::setPdfRendererDir(path);
  }

  if (!ThirdParty::checkOtlut()) {
    QString path = ThirdParty::autodetectOtlut();
    if (!path.isEmpty()) ThirdParty::setOtlutDir(path);
  }

  // Auto detect Rhubarb
  if (!ThirdParty::checkRhubarb()) {
    QString path = ThirdParty::autodetectRhubarb();
    if (!path.isEmpty()) ThirdParty::setRhubarbDir(path);
  }
}

//=============================================================================
// FFmpeg interface
//-----------------------------------------------------------------------------

#ifdef _WIN32
#define FFMPEG_EXE "/ffmpeg.exe"
#define FFPROBE_EXE "/ffprobe.exe"
#else
#define FFMPEG_EXE "/ffmpeg"
#define FFPROBE_EXE "/ffprobe"
#endif

//-----------------------------------------------------------------------------

void getFFmpegVideoSupported(QStringList &exts) {
  exts.append("gif");
  exts.append("mp4");
  exts.append("webm");
}

//-----------------------------------------------------------------------------

void getFFmpegAudioSupported(QStringList &exts) {
  exts.append("mp3");
  exts.append("ogg");
  exts.append("flac");
}

//-----------------------------------------------------------------------------

QString defaultFFmpegDir() {
#ifdef MACOSX
  // Contents/Resources/ffmpeg of the application; every program of the bundle
  // runs from Contents/MacOS.
  return "../Resources/ffmpeg";
#elif defined(_WIN32)
  // The ffmpeg folder beside OpenToonz.exe in the release archive. The leading
  // dot makes findFFmpeg and runFFmpeg resolve it against the program's folder.
  return "./ffmpeg";
#else
  return "";
#endif
}

//-----------------------------------------------------------------------------

bool findFFmpeg(QString dir) {
  // Relative path
  if (dir.isEmpty() || dir.at(0) == QLatin1Char('.')) {
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  }

  // Check if both executables exist
  return TSystem::doesExistFileOrLevel(TFilePath(dir + FFMPEG_EXE)) &&
         TSystem::doesExistFileOrLevel(TFilePath(dir + FFPROBE_EXE));
}

//-----------------------------------------------------------------------------

bool checkFFmpeg() {
  // Path in preferences
  return findFFmpeg(Preferences::instance()->getFfmpegPath());
}

//-----------------------------------------------------------------------------

QString autodetectFFmpegViaPath() {
  // Searched in-process: a launcher starts only the programs it was given, and
  // looking one up must not start `which`.
  const QString executable = QStandardPaths::findExecutable(
#ifdef _WIN32
      "ffmpeg.exe"
#else
      "ffmpeg"
#endif
  );
  if (executable.isEmpty()) return "";

  const QString pathDir = QFileInfo(executable).dir().path();
  return findFFmpeg(pathDir) ? pathDir : "";
}

QString autodetectFFmpeg() {
  QString dir = Preferences::instance()->getFfmpegPath();
  if (findFFmpeg(dir)) return dir;

  QString pathDir = autodetectFFmpegViaPath();
  if (!pathDir.isEmpty()) return pathDir;

  if (findFFmpeg(".")) return ".";
  if (findFFmpeg("./ffmpeg")) return "./ffmpeg";
  if (findFFmpeg("./ffmpeg/bin")) return "./ffmpeg/bin";
  if (findFFmpeg("./FFmpeg")) return "./FFmpeg";
  if (findFFmpeg("./FFmpeg/bin")) return "./FFmpeg/bin";

#ifndef _WIN32
  if (findFFmpeg("/usr/local/bin")) return "/usr/local/bin";
  if (findFFmpeg("/usr/bin")) return "/usr/bin";
  if (findFFmpeg("/bin")) return "/bin";
#endif

  return "";
}

//-----------------------------------------------------------------------------

QString getFFmpegDir() {
  return Preferences::instance()->getStringValue(ffmpegPath);
}

//-----------------------------------------------------------------------------

void setFFmpegDir(const QString &dir) {
  QString path = Preferences::instance()->getFfmpegPath();
  if (path != dir) Preferences::instance()->setValue(ffmpegPath, dir);
}

//-----------------------------------------------------------------------------

int getFFmpegTimeout() {
  return Preferences::instance()->getIntValue(ffmpegTimeout);
}

//-----------------------------------------------------------------------------

void setFFmpegTimeout(int secs) {
  int timeout = Preferences::instance()->getIntValue(ffmpegTimeout);
  if (secs != timeout) Preferences::instance()->setValue(ffmpegTimeout, secs);
}

//-----------------------------------------------------------------------------

void runFFmpeg(QProcess &process, const QStringList &arguments) {
  QString dir = Preferences::instance()->getFfmpegPath();
  if (dir.isEmpty() || dir.at(0) == '.')  // Relative path
    dir = QCoreApplication::applicationDirPath() + "/" + dir;

  startProgram(process, Program::FFmpeg, dir + FFMPEG_EXE, arguments);
}

//-----------------------------------------------------------------------------

void runFFprobe(QProcess &process, const QStringList &arguments) {
  QString dir = Preferences::instance()->getFfmpegPath();
  if (dir.isEmpty() || dir.at(0) == '.')  // Relative path
    dir = QCoreApplication::applicationDirPath() + "/" + dir;

  startProgram(process, Program::FFprobe, dir + FFPROBE_EXE, arguments);
}

QStringList getFFmpegFrameSyncArgs() {
  QString dir = getFFmpegDir();
  if (dir.isEmpty() || dir.startsWith('.'))
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  const QFileInfo executable(dir + FFMPEG_EXE);
  const QString identity = executable.absoluteFilePath() + "\n" +
      QString::number(executable.size()) + "\n" +
      QString::number(executable.lastModified().toMSecsSinceEpoch());
  static QMutex mutex;
  static QString cachedIdentity;
  static QStringList cachedArgs;
  {
    QMutexLocker lock(&mutex);
    if (identity == cachedIdentity) return cachedArgs;
  }

  // Capability detection also handles development/vendor version strings.
  // -vsync was deprecated in favor of -fps_mode and is now removed, while
  // older supported installations may not yet advertise -fps_mode.
  QProcess process;
  startProgram(process, Program::FFmpeg, executable.absoluteFilePath(),
               {"-hide_banner", "-h", "full"});
  const bool finished = process.waitForFinished(8000);
  if (!finished && process.state() != QProcess::NotRunning) {
    process.kill();
    process.waitForFinished(3000);
  }
  if (!finished || process.exitStatus() != QProcess::NormalExit ||
      process.exitCode() != 0)
    throw TException("Cannot query FFmpeg frame synchronization options");
  const QByteArray help = process.readAllStandardOutput() +
                           process.readAllStandardError();
  QStringList args;
  if (help.contains("-fps_mode")) args << "-fps_mode" << "passthrough";
  else if (help.contains("-vsync")) args << "-vsync" << "0";
  else throw TException("FFmpeg has no supported frame passthrough option");
  {
    QMutexLocker lock(&mutex);
    cachedIdentity = identity;
    cachedArgs = args;
  }
  return args;
}

#ifdef _WIN32
#define PDFTOPPM_EXE "/pdftoppm.exe"
#else
#define PDFTOPPM_EXE "/pdftoppm"
#endif

bool findPdfRenderer(const QString &path) {
  QString dir = path;
  if (dir.isEmpty() || dir.at(0) == '.')
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  return TSystem::doesExistFileOrLevel(TFilePath(dir + PDFTOPPM_EXE));
}

bool checkPdfRenderer() {
  return findPdfRenderer(Preferences::instance()->getPdfRendererPath());
}

QString autodetectPdfRenderer() {
  const QString configured = Preferences::instance()->getPdfRendererPath();
  if (findPdfRenderer(configured)) return configured;
  for (const QString &dir :
       {QString("."), QString("./poppler"), QString("./poppler/bin")})
    if (findPdfRenderer(dir)) return dir;
  const QString executable = QStandardPaths::findExecutable(
#ifdef _WIN32
      "pdftoppm.exe"
#else
      "pdftoppm"
#endif
  );
  return executable.isEmpty() ? QString() : QFileInfo(executable).dir().path();
}

void setPdfRendererDir(const QString &dir) {
  Preferences::instance()->setValue(pdfRendererPath, dir);
}

void runPdfRenderer(QProcess &process, const QStringList &arguments) {
  QString dir = Preferences::instance()->getPdfRendererPath();
  if (dir.isEmpty() || dir.at(0) == '.')
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  startProgram(process, Program::PdfRenderer, dir + PDFTOPPM_EXE, arguments);
}

//=============================================================================
// OTLUT interface
//-----------------------------------------------------------------------------

#ifdef _WIN32
#define OTLUT_EXE "/otlut.exe"
#else
#define OTLUT_EXE "/otlut"
#endif

bool findOtlut(QString dir) {
  if (dir.isEmpty() || dir.at(0) == '.')
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  return TSystem::doesExistFileOrLevel(TFilePath(dir + OTLUT_EXE));
}

bool checkOtlut() {
  return findOtlut(Preferences::instance()->getOtlutPath());
}

QString autodetectOtlut() {
  // Prefer a portable/bundled helper next to the OpenToonz executable.
  if (findOtlut(".")) return ".";

  const QString configured = Preferences::instance()->getOtlutPath();
  if (findOtlut(configured)) return configured;

  const QString executable = QStandardPaths::findExecutable(
#ifdef _WIN32
      "otlut.exe"
#else
      "otlut"
#endif
  );
  if (!executable.isEmpty()) return QFileInfo(executable).dir().path();

#ifndef _WIN32
  if (findOtlut("/usr/local/bin")) return "/usr/local/bin";
  if (findOtlut("/usr/bin")) return "/usr/bin";
  if (findOtlut("/bin")) return "/bin";
#endif

  return "";
}

QString getOtlutDir() {
  return Preferences::instance()->getStringValue(otlutPath);
}

void setOtlutDir(const QString &dir) {
  if (Preferences::instance()->getOtlutPath() != dir)
    Preferences::instance()->setValue(otlutPath, dir);
}

void runOtlut(QProcess &process, const QStringList &arguments) {
  QString dir = Preferences::instance()->getOtlutPath();
  if (dir.isEmpty() || dir.at(0) == '.')
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  startProgram(process, Program::Otlut, dir + OTLUT_EXE, arguments);
}

//-----------------------------------------------------------------------------

void runFFmpegAudio(QProcess &process, QString srcPath, QString dstPath,
                    int samplerate, int bpp, int channels) {
  QStringList args;
  args << "-y";
  args << "-i";
  args << srcPath;
  args << "-f";
  switch (bpp) {
  case 8:  // unsigned
    args << "u8";
    break;
  case 16:
    args << "s16le";
    break;
  case 24:
    args << "s24le";
    break;
  case 32:  // floating-point
    args << "f32le";
    break;
  default:
    return;
  }
  args << "-ac";
  args << QString::number(channels);
  args << "-ar";
  args << QString::number(samplerate);
  args << dstPath;

  ThirdParty::runFFmpeg(process, args);
}

//-----------------------------------------------------------------------------

bool readFFmpegAudio(QProcess& process, QByteArray& rawData) {
  rawData.clear();
  const int timeoutMs =
      int(qBound<qint64>(qint64(1000), qint64(getFFmpegTimeout()) * 1000,
                         qint64(std::numeric_limits<int>::max())));
  // waitForFinished also waits for startup within the same timeout. An open,
  // already-finished process still owns readable output and its exit status.
  bool finished =
      process.isOpen() && process.error() != QProcess::FailedToStart;
  if (process.state() != QProcess::NotRunning)
    finished = process.waitForFinished(timeoutMs);
  const bool success = finished &&
                       process.exitStatus() == QProcess::NormalExit &&
                       process.exitCode() == 0;
  if (success)
    rawData = process.readAllStandardOutput();
  else {
    const QByteArray errorOutput =
        process.isOpen() ? process.readAllStandardError().right(2048)
                         : QByteArray();
    qWarning().noquote() << "FFmpeg audio decode failed:" << process.program()
                         << process.errorString() << "exit"
                         << (process.exitStatus() == QProcess::NormalExit
                                 ? process.exitCode()
                                 : -1)
                         << QString::fromLocal8Bit(errorOutput);
    process.kill();
  }
  // Stop failed children before close() drains stdin, then reap and close I/O.
  process.close();
  return success;
}

//=============================================================================
// Rhubarb interface
//-----------------------------------------------------------------------------

#ifdef _WIN32
#define RHUBARB_EXE "/rhubarb.exe"
#else
#define RHUBARB_EXE "/rhubarb"
#endif

//-----------------------------------------------------------------------------

bool findRhubarb(QString dir) {
  // Rhubarb executable

  // Relative path
  if (dir.isEmpty() || dir.at(0) == QLatin1Char('.')) {
    dir = QCoreApplication::applicationDirPath() + "/" + dir;
  }

  // Check if executable exist
  return TSystem::doesExistFileOrLevel(TFilePath(dir + RHUBARB_EXE));
}

//-----------------------------------------------------------------------------

bool checkRhubarb() {
  // Path in preferences
  return findRhubarb(Preferences::instance()->getRhubarbPath());
}

//-----------------------------------------------------------------------------

QString autodetectRhubarb() {
  QString dir = Preferences::instance()->getRhubarbPath();
  if (findRhubarb(dir)) return dir;

  if (findRhubarb(".")) return ".";
  if (findRhubarb("./rhubarb")) return "./rhubarb";
  if (findRhubarb("./rhubarb/bin")) return "./rhubarb/bin";
  if (findRhubarb("./Rhubarb-Lip-Sync")) return "./Rhubarb-Lip-Sync";

#ifndef _WIN32
  if (findRhubarb("/usr/local/bin")) return "/usr/local/bin";
  if (findRhubarb("/usr/bin")) return "/usr/bin";
  if (findRhubarb("/bin")) return "/bin";
#endif

  return "";
}

//-----------------------------------------------------------------------------

void runRhubarb(QProcess &process, const QStringList &arguments) {
  QString dir = Preferences::instance()->getRhubarbPath();
  if (dir.isEmpty() || dir.at(0) == '.')  // Relative path
    dir = QCoreApplication::applicationDirPath() + "/" + dir;

  startProgram(process, Program::Rhubarb, dir + RHUBARB_EXE, arguments);
}

//-----------------------------------------------------------------------------

QString getRhubarbDir() {
  return Preferences::instance()->getStringValue(rhubarbPath);
}

//-----------------------------------------------------------------------------

void setRhubarbDir(const QString &dir) {
  QString path = Preferences::instance()->getRhubarbPath();
  if (path != dir) Preferences::instance()->setValue(rhubarbPath, dir);
}

//-----------------------------------------------------------------------------

int getRhubarbTimeout() {
  return Preferences::instance()->getIntValue(rhubarbTimeout);
}

//-----------------------------------------------------------------------------

void setRhubarbTimeout(int secs) {
  int timeout = Preferences ::instance()->getIntValue(rhubarbTimeout);
  if (secs != timeout) Preferences::instance()->setValue(rhubarbTimeout, secs);
}

//-----------------------------------------------------------------------------

int waitAsyncProcess(const QProcess &process, int timeout) {
  // A start that failed (the program is missing, a launcher refused it) emitted
  // its error before this wait could listen, so no signal is left to wait for.
  if (process.state() == QProcess::NotRunning &&
      process.error() == QProcess::FailedToStart)
    return -1;

  QEventLoop eloop;
  QTimer timer;
  timer.connect(&timer, &QTimer::timeout, &eloop, [&eloop] { eloop.exit(-2); });
  QMetaObject::Connection con1 = process.connect(
      &process, &QProcess::errorOccurred, &eloop, [&eloop] { eloop.exit(-1); });
  QMetaObject::Connection con2 = process.connect(
      &process,
      static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(
          &QProcess::finished),
      &eloop, &QEventLoop::quit);
  if (timeout >= 0) timer.start(timeout);

  int result = eloop.exec();
  process.disconnect(con1);
  process.disconnect(con2);

  return result;
}

//-----------------------------------------------------------------------------

}  // namespace ThirdParty
