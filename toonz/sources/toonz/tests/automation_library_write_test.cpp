#include "automation_library_items.h"
#include "automation_library_write.h"

#include "automation.h"

#include <QByteArray>

#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// The sidecar the worker writes is read back field for field, earlier level
// folders included, and stays readable by the native reader's rules: no
// DTD, one element of each known kind, known kinds only.
void sidecarsRoundTrip() {
  LibrarySidecar written;
  written.id          = "5b1c0a3e-0000-4000-8000-000000000001";
  written.revision    = 3;
  written.kind        = "rig";
  written.sourceScene = "";
  written.levelFolder = "Hero_r3";
  written.superseded  = QStringList{"Hero_r2", "Hero_r1"};
  LibrarySidecar read;
  require(parseLibrarySidecar(librarySidecarBytes(written), read),
          "a written sidecar does not parse");
  require(read.id == written.id && read.revision == 3 && read.kind == "rig" &&
              read.levelFolder == "Hero_r3" &&
              read.superseded == written.superseded,
          "a sidecar changed through a write and a read");
  const QByteArray native =
      "<?xml version=\"1.0\"?><libraryItem version=\"1\"><id>a</id>"
      "<revision>1</revision><kind>symbol</kind><sourceScene>s"
      "</sourceScene><future>x</future></libraryItem>";
  require(parseLibrarySidecar(native, read) && read.superseded.isEmpty(),
          "a native sidecar with an unknown element was refused");
  require(!parseLibrarySidecar(
              QByteArray(native).replace("<kind>symbol", "<kind>other"), read),
          "an unknown kind was admitted");
  require(
      !parseLibrarySidecar(
          QByteArray(native).replace("<future>x</future>", "<id>b</id>"), read),
      "a repeated id was admitted");
  require(!parseLibrarySidecar(
              QByteArray(native).replace(
                  "<future>x</future>",
                  "<supersededLevelFolder>../x</supersededLevelFolder>"),
              read),
          "an unsafe earlier level folder was admitted");
  require(!parseLibrarySidecar("<!DOCTYPE x>" + native, read),
          "a DTD was admitted");
}

// Level folders are ASCII names the scene file writes without escaping, one
// per revision.
void levelFoldersArePlainAscii() {
  require(libraryLevelFolder("Hero", 1) == "Hero_r1", "plain name");
  require(libraryLevelFolder("Héros & co", 12) == "H_ros _ co_r12",
          "other characters become underscores");
  require(libraryLevelFolder("...", 2) == "____r2", "punctuation only");
}

// Only the package's own assets are renamed; any other $scenefolder file
// refuses the template.
void templateScenesNameTheirFolder() {
  const QByteArray scene =
      "<path>\n  \"$scenefolder/assets/level-0.pli\"\n</path>"
      "<path>\n  \"$scenefolder/assets/level-1..png\"\n</path>";
  const QByteArray rewritten = libraryTemplateScene(scene, "Hero_r2");
  require(rewritten.count("\"$scenefolder/Hero_r2/level-0.pli\"") == 1 &&
              rewritten.count("\"$scenefolder/Hero_r2/level-1..png\"") == 1 &&
              !rewritten.contains("assets/"),
          "the template scene does not name its level folder");
  bool refused = false;
  try {
    libraryTemplateScene(scene + "\"$scenefolder/provenance/x.tnz\"", "F_r1");
  } catch (const Error& error) {
    refused = error.code == "unsupported_level" &&
              error.details.value("reason") == "unpackaged_reference";
  }
  require(refused, "a reference outside the package assets was rewritten");
}

void iconsAreBoundedPngs() {
  QByteArray png("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
  const auto size = [](QByteArray bytes, quint32 width, quint32 height) {
    for (const quint32 value : {width, height})
      for (int shift = 24; shift >= 0; shift -= 8)
        bytes.append(char((value >> shift) & 0xff));
    return bytes + QByteArray(13, '\0');
  };
  require(libraryIconAdmissible(size(png, 64, 64)), "a small PNG refused");
  require(!libraryIconAdmissible(size(png, 2048, 64)),
          "a PNG over 1024 pixels admitted");
  require(!libraryIconAdmissible("not a png at all, just text bytes here."),
          "a non-PNG admitted");
}

}  // namespace

void runAutomationLibraryWriteTests(Context& context) {
  Q_UNUSED(context);
  sidecarsRoundTrip();
  levelFoldersArePlainAscii();
  templateScenesNameTheirFolder();
  iconsAreBoundedPngs();
}

}  // namespace GroundzeroAutomation
