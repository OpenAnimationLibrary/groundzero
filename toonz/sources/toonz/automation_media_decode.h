#pragma once

#include <QString>
#include <QStringList>

class QFile;

namespace GroundzeroAutomation {
class Context;

// Largest dependency file the media_decode check decodes.
constexpr qint64 MediaDecodeFileLimitBytes = 256LL * 1024 * 1024;
// Files one media helper decodes before the worker starts another.
constexpr int MediaFilesPerHelper = 64;

// Full mode (cast.relink.probe): every drawing of a level file is decoded, one
// helper per probe, and one JSON line is written per drawing.
// Drawings a probe admits in one source.
constexpr int MediaFullMaxDrawings = 256;
// Wall-clock bound of one full-mode helper, start-up included.
constexpr int MediaFullDeadlineMs = 60000;
// Memory and output bounds of one full-mode helper.
constexpr qint64 MediaFullMemoryBytes = 1024LL * 1024 * 1024;
constexpr qint64 MediaFullOutputBytes = 2LL * 1024 * 1024;
// The parse-helper kind that runs full mode.
constexpr char MediaFullParseKind[] = "media_full";

// The extensions media_decode decodes; every other one is unsupported_format.
const QStringList& mediaDecodeFormats();

// Run the media helper side: decode each file of <workspace>/manifest.json
// and write one JSON line per file as soon as it is decoded, so a crash on a
// later file leaves the earlier answers.
//
// Args:
//   context: Private helper context whose workspace holds the copies.
//   output: Reserved protocol output that receives the lines.
// Returns:
//   Process exit code; 0 when every file was answered.
int runMediaDecodeHelper(Context& context, QFile& output);

// Run the full-mode helper side: decode every drawing of each file of
// <workspace>/manifest.json (entries {index, file, format} with format pli,
// tlv or png) and write, per file, one line per drawing
//   {index, drawing {number, suffix}, result, width, height, dpi_x, dpi_y,
//    message}
// as soon as it is decoded, then one closing line
//   {index, file_done: true, result, level_type, drawings, palette, message}
// so a crash on a later drawing leaves the earlier answers and a file
// without its closing line is the one that failed. A tlv's palette is the
// .tpl beside its copy. A level that lists more than MediaFullMaxDrawings
// drawings is answered too_many_drawings without decoding any.
//
// Args:
//   context: Private helper context whose workspace holds the copies.
//   output: Reserved protocol output that receives the lines.
// Returns:
//   Process exit code; 0 when every file was answered.
int runMediaDecodeFullHelper(Context& context, QFile& output);

}  // namespace GroundzeroAutomation
