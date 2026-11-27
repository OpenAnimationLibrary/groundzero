#pragma once

#ifndef THIRDPARTY_INCLUDED
#define THIRDPARTY_INCLUDED

#include "tcommon.h"

#include <QProcess>
#include <QString>
#include <QStringList>

#include <functional>

#undef DVAPI
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#else
#define DVAPI DV_IMPORT_API
#endif

namespace ThirdParty {

//-----------------------------------------------------------------------------
// Program launcher
//
// Every program this library starts (FFmpeg, FFprobe, pdftoppm, otlut,
// Rhubarb) is started by one function. When a launcher is set, that function
// hands the start to it instead of starting the process: the MCP worker sets
// one that runs the program under its helper policy and operating-system
// sandbox. With no launcher the program starts as it always did.

enum class Program { FFmpeg, FFprobe, PdfRenderer, Otlut, Rhubarb };

// What one start reads and writes beyond the program's own folder, taken from
// its arguments. Only absolute paths that exist are named: a relative path, a
// URL or a pipe ("-") is never an access, so a program is given no more than
// the caller's own paths.
struct ProgramAccess {
  // Files it reads (an `-i` input, ffprobe's input).
  QStringList readFiles;
  // Folders it reads (the folder of a numbered input such as frame%06d.png).
  QStringList readDirectories;
  // Folders it writes (the folder of its output file or sequence).
  QStringList writeDirectories;
};

struct ProgramStart {
  Program program = Program::FFmpeg;
  // The executable's absolute path.
  QString executable;
  QStringList arguments;
  ProgramAccess access;
};

// Starts `start.executable` in `process`. The caller has configured the
// process's channels and supervises it; a launcher that refuses a start
// leaves the process unstarted with QProcess::FailedToStart, as a program
// that does not exist does.
using ProgramLauncher =
    std::function<void(QProcess &process, const ProgramStart &start)>;

// Sets the launcher every later start goes through; an empty function
// restores plain starts. Called once at start-up, before any thread starts a
// program.
DVAPI void setProgramLauncher(ProgramLauncher launcher);

// The access a start of `program` with `arguments` has: for FFmpeg every
// `-i` input and the last argument as the output, for FFprobe its input; none
// for the other programs.
DVAPI ProgramAccess programAccess(Program program,
                                  const QStringList &arguments);

//-----------------------------------------------------------------------------

DVAPI void initialize();

//-----------------------------------------------------------------------------

DVAPI void getFFmpegVideoSupported(QStringList &exts);
DVAPI void getFFmpegAudioSupported(QStringList &exts);

// Where the application's own package keeps ffmpeg and ffprobe: a folder relative to the folder of
// the running program, so it resolves the way every relative path of findFFmpeg does. Empty where
// the package keeps none. It is the default of the FFmpeg Path preference; a path the person sets
// replaces it.
DVAPI QString defaultFFmpegDir();

DVAPI bool findFFmpeg(QString dir);
DVAPI bool checkFFmpeg();
DVAPI QString autodetectFFmpeg();

DVAPI QString getFFmpegDir();
DVAPI void setFFmpegDir(const QString &dir);
DVAPI int getFFmpegTimeout();
DVAPI void setFFmpegTimeout(int secs);

DVAPI void runFFmpeg(QProcess &process, const QStringList &arguments);
DVAPI void runFFprobe(QProcess &process, const QStringList &arguments);
// Preserve every decoded frame across old and current FFmpeg releases.
// Queries the configured executable once per file revision; throws on failure.
DVAPI QStringList getFFmpegFrameSyncArgs();

DVAPI bool checkPdfRenderer();
DVAPI QString autodetectPdfRenderer();
DVAPI void setPdfRendererDir(const QString &dir);
DVAPI void runPdfRenderer(QProcess &process, const QStringList &arguments);

DVAPI bool findOtlut(QString dir);
DVAPI bool checkOtlut();
DVAPI QString autodetectOtlut();
DVAPI QString getOtlutDir();
DVAPI void setOtlutDir(const QString &dir);
DVAPI void runOtlut(QProcess &process, const QStringList &arguments);

DVAPI void runFFmpegAudio(QProcess &process, QString srcPath, QString dstPath,
                          int samplerate = 44100, int bpp = 16,
                          int channels = 2);
DVAPI bool readFFmpegAudio(QProcess &process, QByteArray &rawData);

//-----------------------------------------------------------------------------

DVAPI bool findRhubarb(QString dir);
DVAPI bool checkRhubarb();
DVAPI QString autodetectRhubarb();

DVAPI QString getRhubarbDir();
DVAPI void setRhubarbDir(const QString &dir);
DVAPI int getRhubarbTimeout();
DVAPI void setRhubarbTimeout(int secs);

DVAPI void runRhubarb(QProcess &process, const QStringList &arguments);

//-----------------------------------------------------------------------------

// return  0 = No error
// return -1 = error code
// return -2 = timed out
DVAPI int waitAsyncProcess(const QProcess &process, int timeout);

//-----------------------------------------------------------------------------

}  // namespace ThirdParty

#endif
