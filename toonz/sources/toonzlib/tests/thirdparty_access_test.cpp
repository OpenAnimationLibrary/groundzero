// Regression test of the access a program start has (thirdparty.h): the files
// and folders ThirdParty::programAccess takes from FFmpeg's and FFprobe's
// arguments. A program launcher runs the program under exactly this access, so
// a path the arguments do not name, a relative path, a URL or a pipe must never
// appear in it.

#include "thirdparty.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void touch(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly), "Cannot create a fixture file");
}

struct Fixture {
  QTemporaryDir temporary;
  QDir root;
  QString input;
  QString cache;
  QString out;

  Fixture() {
    require(temporary.isValid(), "Cannot create test storage");
    root  = QDir(temporary.path());
    input = root.filePath("source movie.mp4");
    touch(input);
    cache = root.filePath("cache");
    out   = root.filePath("out folder");
    require(QDir().mkpath(cache) && QDir().mkpath(out),
            "Cannot create fixture folders");
  }
};

bool isEmpty(const ThirdParty::ProgramAccess &access) {
  return access.readFiles.isEmpty() && access.readDirectories.isEmpty() &&
         access.writeDirectories.isEmpty();
}

//------------------------------------------------------------------

// A render to a file: the output's folder is written, nothing else.
void outputFolderIsWritten() {
  const Fixture fixture;
  const QString output = fixture.out + "/.groundzero-AbC123.mp4";
  touch(output);
  const ThirdParty::ProgramAccess access = ThirdParty::programAccess(
      ThirdParty::Program::FFmpeg,
      {"-f", "rawvideo", "-video_size", "96x64", "-i", "-", "-c:v", "libx264",
       "-y", output});
  require(access.writeDirectories == QStringList{fixture.out},
          "The output file's folder is not the one folder written");
  require(access.readFiles.isEmpty() && access.readDirectories.isEmpty(),
          "A piped input was given a read access");
}

// A file input is read by name; a numbered sequence by its folder.
void inputsAreReadByNameOrFolder() {
  const Fixture fixture;
  const QString sequence = fixture.cache + "/export_x_in%06d.png";
  const QString audio    = fixture.cache + "/export_x_in.raw";
  touch(audio);
  const ThirdParty::ProgramAccess access = ThirdParty::programAccess(
      ThirdParty::Program::FFmpeg,
      {"-start_number", "1", "-i", sequence, "-f", "s16le", "-i", audio,
       "-y", fixture.out + "/movie.mp4"});
  require(access.readDirectories == QStringList{fixture.cache},
          "A numbered input is not read by its folder");
  require(access.readFiles == QStringList{audio},
          "A file input is not read by name");
  require(access.writeDirectories == QStringList{fixture.out},
          "The movie's folder is not written");
}

// Decoding to a pipe writes nothing: the last argument is the pipe.
void decodeToAPipeWritesNothing() {
  const Fixture fixture;
  const ThirdParty::ProgramAccess access = ThirdParty::programAccess(
      ThirdParty::Program::FFmpeg,
      {"-y", "-i", fixture.input, "-f", "s16le", "-ac", "2", "-ar", "44100",
       "-"});
  require(access.readFiles == QStringList{fixture.input} &&
              access.readDirectories.isEmpty() &&
              access.writeDirectories.isEmpty(),
          "Decoding to a pipe was given a write access");
}

// Frame extraction writes its numbered output's folder and reads the source.
void extractionWritesItsFramesFolder() {
  const Fixture fixture;
  const ThirdParty::ProgramAccess access = ThirdParty::programAccess(
      ThirdParty::Program::FFmpeg,
      {"-threads", "auto", "-i", fixture.input, "-y", "-map", "0:v:0", "-f",
       "image2", fixture.cache + "/frame%06d.png"});
  require(access.readFiles == QStringList{fixture.input} &&
              access.writeDirectories == QStringList{fixture.cache},
          "Frame extraction was not given its source and its frames folder");
}

// The value of the last `-i` is an input, never an output.
void aLastInputIsNotAnOutput() {
  const Fixture fixture;
  const ThirdParty::ProgramAccess access = ThirdParty::programAccess(
      ThirdParty::Program::FFmpeg, {"-hide_banner", "-i", fixture.input});
  require(access.readFiles == QStringList{fixture.input} &&
              access.writeDirectories.isEmpty(),
          "The last input was taken for an output");
}

// A relative path, a URL, a pipe protocol, an option and a missing folder name
// no access.
void nothingElseIsAnAccess() {
  const Fixture fixture;
  const QStringList names{"relative/out.mp4",
                          "http://example.invalid/x.mp4",
                          "pipe:1",
                          "-formats",
                          "full",
                          fixture.root.filePath("missing folder/out.mp4"),
                          fixture.out};
  for (const QString &name : names) {
    const ThirdParty::ProgramAccess access = ThirdParty::programAccess(
        ThirdParty::Program::FFmpeg, {"-i", name, "-y", name});
    require(isEmpty(access), "A path that is no access was given one");
  }
  require(isEmpty(ThirdParty::programAccess(ThirdParty::Program::FFmpeg, {})),
          "A start without arguments has an access");
  require(isEmpty(ThirdParty::programAccess(
              ThirdParty::Program::FFmpeg, {"-hide_banner", "-h", "full"})),
          "The capability query has an access");
}

// FFprobe reads its input, with or without -i, and writes nothing.
void probeReadsItsInput() {
  const Fixture fixture;
  const ThirdParty::ProgramAccess last = ThirdParty::programAccess(
      ThirdParty::Program::FFprobe,
      {"-v", "error", "-of", "json", fixture.input});
  const ThirdParty::ProgramAccess named = ThirdParty::programAccess(
      ThirdParty::Program::FFprobe, {"-v", "error", "-i", fixture.input});
  for (const ThirdParty::ProgramAccess &access : {last, named})
    require(access.readFiles == QStringList{fixture.input} &&
                access.readDirectories.isEmpty() &&
                access.writeDirectories.isEmpty(),
            "FFprobe was not given exactly its input");
}

// The other programs the library starts have no file access to give.
void otherProgramsHaveNone() {
  const Fixture fixture;
  for (const ThirdParty::Program program :
       {ThirdParty::Program::PdfRenderer, ThirdParty::Program::Otlut,
        ThirdParty::Program::Rhubarb})
    require(isEmpty(ThirdParty::programAccess(
                program, {"-i", fixture.input, fixture.out + "/x"})),
            "A program other than FFmpeg and FFprobe was given an access");
}

// The package's own FFmpeg folder is named relative to the running program,
// never by a build or install path: findFFmpeg and runFFmpeg resolve a path
// that starts with a dot against the program's folder, and take any other as
// it is.
void defaultFolderIsRelativeToTheProgram() {
  const QString folder = ThirdParty::defaultFFmpegDir();
#ifdef MACOSX
  require(folder == "../Resources/ffmpeg",
          "The macOS default is not the bundle's Resources/ffmpeg");
#elif defined(_WIN32)
  require(folder == "./ffmpeg",
          "The Windows default is not the ffmpeg folder beside the program");
#else
  require(folder.isEmpty(), "A platform with no bundled FFmpeg has a default");
#endif
  require(!QDir::isAbsolutePath(folder),
          "The default FFmpeg folder is an absolute path");
  require(folder.isEmpty() || folder.startsWith('.'),
          "The default FFmpeg folder would not be resolved against the "
          "program's folder");
}

}  // namespace

int main() {
  const std::pair<const char *, void (*)()> cases[]{
      {"output folder is written", outputFolderIsWritten},
      {"inputs are read by name or folder", inputsAreReadByNameOrFolder},
      {"decode to a pipe writes nothing", decodeToAPipeWritesNothing},
      {"extraction writes its frames folder", extractionWritesItsFramesFolder},
      {"a last input is not an output", aLastInputIsNotAnOutput},
      {"nothing else is an access", nothingElseIsAnAccess},
      {"probe reads its input", probeReadsItsInput},
      {"other programs have none", otherProgramsHaveNone},
      {"default folder is relative to the program",
       defaultFolderIsRelativeToTheProgram},
  };
  try {
    for (const auto &test : cases) {
      test.second();
      std::cout << "thirdparty-access-test: " << test.first << " PASS\n";
    }
  } catch (const std::exception &error) {
    std::cerr << "thirdparty-access-test: FAIL " << error.what() << '\n';
    return 1;
  }
  return 0;
}
