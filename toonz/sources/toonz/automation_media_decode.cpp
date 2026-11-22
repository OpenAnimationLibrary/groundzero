#include "automation_media_decode.h"
#include "automation.h"
#include "automation_drawing_common.h"

#include "texception.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tsound.h"
#include "tsound_io.h"
#include "ttoonzimage.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <array>
#include <cstdlib>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 MaxManifestBytes = 1024 * 1024;

bool soundFormat(const QString& format) {
  return format == "wav" || format == "aif" || format == "aiff";
}

bool levelFormat(const QString& format) {
  return format == "pli" || format == "tlv";
}

// Width and height of a decoded raster or Toonz raster image; a vector image
// has neither.
void dimensions(const TImageP& image, QJsonObject& row) {
  if (TRasterImageP raster = image) {
    if (TRasterP pixels = raster->getRaster()) {
      row.insert("width", pixels->getLx());
      row.insert("height", pixels->getLy());
    }
  } else if (TToonzImageP toonz = image) {
    row.insert("width", toonz->getSize().lx);
    row.insert("height", toonz->getSize().ly);
  }
}

QJsonObject decoded(int frames, const QString& message) {
  return {{"result", "decoded"},
          {"frames_checked", frames},
          {"width", QJsonValue()},
          {"height", QJsonValue()},
          {"message", message}};
}

QJsonObject corrupt(const QString& message) {
  return {{"result", "corrupt"},
          {"frames_checked", 0},
          {"width", QJsonValue()},
          {"height", QJsonValue()},
          {"message", message.left(512)}};
}

quint32 chunkSize(const QByteArray& bytes, qint64 at, bool bigEndian) {
  const auto* data = reinterpret_cast<const uchar*>(bytes.constData() + at);
  return bigEndian ? qFromBigEndian<quint32>(data)
                   : qFromLittleEndian<quint32>(data);
}

// Whether the RIFF (WAV) or FORM (AIFF) chunks declare more sample bytes than
// the file holds: native readers stop at the end of the file and keep what
// they read, so a truncated stream would otherwise pass.
bool truncatedSound(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return true;
  const QByteArray bytes = file.readAll();
  const bool aiff        = bytes.startsWith("FORM");
  if (!aiff && !bytes.startsWith("RIFF")) return true;
  const QByteArray samples = aiff ? "SSND" : "data";
  for (qint64 at = 12; at + 8 <= bytes.size();) {
    const qint64 size = chunkSize(bytes, at + 4, aiff);
    if (bytes.mid(at, 4) == samples) return at + 8 + size > bytes.size();
    at += 8 + size + (size & 1);
  }
  return true;
}

// A sound: the header, the declared sample stream and every sample.
QJsonObject decodeSound(const TFilePath& path) {
  if (truncatedSound(path.getQString()))
    return corrupt("The sample stream is shorter than its header declares.");
  TSoundTrackP track;
  if (!TSoundTrackReader::load(path, track) || !track)
    return corrupt("The sound decoder read no samples.");
  return decoded(0, QString("%1 samples").arg(track->getSampleCount()));
}

// A level file: its frame list and its first frame.
QJsonObject decodeLevel(const TFilePath& path) {
  TLevelReaderP reader(path);
  if (!reader) return corrupt("No level reader accepts the file.");
  const TLevelP level = reader->loadInfo();
  if (!level || level->getFrameCount() == 0)
    return corrupt("The level lists no frames.");
  const TImageReaderP frame = reader->getFrameReader(level->begin()->first);
  const TImageP image       = frame ? frame->load() : TImageP();
  if (!image) return corrupt("The first frame cannot be decoded.");
  QJsonObject row =
      decoded(1, QString("%1 frames listed").arg(level->getFrameCount()));
  dimensions(image, row);
  return row;
}

quint32 crc32(const char* data, qint64 size) {
  static const std::array<quint32, 256> table = [] {
    std::array<quint32, 256> values{};
    for (quint32 index = 0; index < 256; ++index) {
      quint32 value = index;
      for (int bit = 0; bit < 8; ++bit)
        value = value & 1 ? 0xedb88320u ^ (value >> 1) : value >> 1;
      values[index] = value;
    }
    return values;
  }();
  quint32 crc = 0xffffffffu;
  for (qint64 index = 0; index < size; ++index)
    crc = table[(crc ^ uchar(data[index])) & 0xff] ^ (crc >> 8);
  return crc ^ 0xffffffffu;
}

// Every PNG chunk complete with a matching CRC, ending with IEND: the native
// reader decodes what it can of a damaged stream and returns the rest blank.
QString pngDamage(const QByteArray& bytes) {
  if (!bytes.startsWith("\x89PNG\r\n\x1a\n")) return "No PNG signature.";
  for (qint64 at = 8; at + 12 <= bytes.size();) {
    const qint64 size = qFromBigEndian<quint32>(
        reinterpret_cast<const uchar*>(bytes.constData() + at));
    if (at + 12 + size > bytes.size()) return "A PNG chunk is truncated.";
    const quint32 stored = qFromBigEndian<quint32>(
        reinterpret_cast<const uchar*>(bytes.constData() + at + 8 + size));
    if (crc32(bytes.constData() + at + 4, size + 4) != stored)
      return "A PNG chunk fails its CRC.";
    if (bytes.mid(at + 4, 4) == "IEND") return {};
    at += 12 + size;
  }
  return "The PNG has no IEND chunk.";
}

// The container checks native readers skip: a JPEG must carry its EOI
// marker and a BMP must hold the size its header declares.
QString containerDamage(const QString& path, const QString& format) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return "The copy cannot be read.";
  const QByteArray bytes = file.readAll();
  if (format == "png") return pngDamage(bytes);
  if ((format == "jpg" || format == "jpeg") &&
      (!bytes.startsWith("\xff\xd8") || bytes.lastIndexOf("\xff\xd9") < 2))
    return "The JPEG stream has no EOI marker.";
  if (format == "bmp" &&
      (bytes.size() < 6 || !bytes.startsWith("BM") ||
       qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(
           bytes.constData() + 2)) > quint32(bytes.size())))
    return "The BMP is shorter than its header declares.";
  return {};
}

// An image file: its container, its header and the full image.
QJsonObject decodeImage(const TFilePath& path, const QString& format) {
  const QString damage = containerDamage(path.getQString(), format);
  if (!damage.isEmpty()) return corrupt(damage);
  TImageP image;
  if (!TImageReader::load(path, image) || !image)
    return corrupt("The image cannot be decoded.");
  QJsonObject row = decoded(1, QString());
  dimensions(image, row);
  return row;
}

#ifdef BUILD_UI_PORT_TESTS
// Test-only: a file that starts with this marker crashes the helper, standing
// for a native decoder that crashes on corrupt input.
void crashOnMarker(const QString& path) {
  QFile file(path);
  if (file.open(QIODevice::ReadOnly) &&
      file.read(24).startsWith("GROUNDZERO-TEST-CRASH"))
    std::abort();
}
#endif

QJsonObject decode(const QString& path, const QString& format) {
#ifdef BUILD_UI_PORT_TESTS
  crashOnMarker(path);
#endif
  const TFilePath file(path.toStdWString());
  try {
    if (soundFormat(format)) return decodeSound(file);
    if (levelFormat(format)) return decodeLevel(file);
    return decodeImage(file, format);
  } catch (const TException& error) {
    return corrupt(QString::fromStdWString(error.getMessage()));
  } catch (const std::exception& error) {
    return corrupt(QString::fromUtf8(error.what()));
  } catch (...) {
    return corrupt("Unrecognized native error.");
  }
}

// ------------------------------------------------------------ full mode --

bool writeLine(QFile& output, const QJsonObject& row) {
  const QByteArray line =
      QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
  return output.write(line) == line.size() && output.flush();
}

// The DPI a decoded raster or Toonz raster drawing carries, when it has one.
void dpiOf(const TImageP& image, QJsonObject& row) {
  double dpiX = 0, dpiY = 0;
  if (TRasterImageP raster = image)
    raster->getDpi(dpiX, dpiY);
  else if (TToonzImageP toonz = image)
    toonz->getDpi(dpiX, dpiY);
  if (dpiX > 0 && dpiY > 0) {
    row.insert("dpi_x", dpiX);
    row.insert("dpi_y", dpiY);
  }
}

QJsonObject drawingFacts(const TImageP& image) {
  QJsonObject row{{"width", QJsonValue()},
                  {"height", QJsonValue()},
                  {"dpi_x", QJsonValue()},
                  {"dpi_y", QJsonValue()}};
  dimensions(image, row);
  dpiOf(image, row);
  return row;
}

// The palette of a level as the persistence profile admits it.
QJsonObject paletteFacts(TPalette* palette, int maximumFrame) {
  if (!palette)
    return {{"present", false},
            {"styles", 0},
            {"pages", 0},
            {"admitted", false},
            {"detail", "The level has no palette."}};
  QJsonObject facts{{"present", true},
                    {"styles", palette->getStyleCount()},
                    {"pages", palette->getPageCount()}};
  try {
    DrawingCommon::validatePaletteProfile(palette, maximumFrame);
    facts.insert("admitted", true);
    facts.insert("detail", QString());
  } catch (const Error& error) {
    facts.insert("admitted", false);
    facts.insert("detail", error.message.left(256));
  }
  return facts;
}

// The line that closes a file: its result and what it holds.
QJsonObject closing(int index, const QString& levelType, int drawings,
                    const QString& result, const QString& message) {
  return {{"index", index},
          {"file_done", true},
          {"result", result},
          {"level_type", levelType},
          {"drawings", drawings},
          {"palette", QJsonValue()},
          {"width", QJsonValue()},
          {"height", QJsonValue()},
          {"dpi_x", QJsonValue()},
          {"dpi_y", QJsonValue()},
          {"message", message.left(512)}};
}

// A level file: every drawing is decoded in turn and answered as soon as it
// is, so a crash leaves the drawings before it. Returns false when the
// protocol output cannot be written.
bool decodeLevelFull(int index, const QString& path, const QString& format,
                     QFile& output) {
  const bool vector          = format == "pli";
  const QString levelType    = vector ? "vector" : "toonz_raster";
  const TFilePath file(path.toStdWString());
  TLevelReaderP reader(file);
  if (!reader)
    return writeLine(output, closing(index, levelType, 0, "corrupt",
                                     "No level reader accepts the file."));
  const TLevelP level = reader->loadInfo();
  if (!level || level->getFrameCount() == 0)
    return writeLine(output, closing(index, levelType, 0, "corrupt",
                                     "The level lists no frames."));
  const int drawings = int(level->getFrameCount());
  QJsonObject last =
      closing(index, levelType, drawings, "decoded", QString());
  last.insert("palette",
              paletteFacts(level->getPalette(),
                           vector ? DrawingCommon::kMaxVectorFrame : 999999));
  if (drawings > MediaFullMaxDrawings) {
    last.insert("result", "too_many_drawings");
    last.insert("message", "The level lists more than 256 drawings.");
    return writeLine(output, last);
  }
  int corruptCount = 0;
  for (auto entry = level->begin(); entry != level->end(); ++entry) {
    const TFrameId frame            = entry->first;
    const TImageReaderP frameReader = reader->getFrameReader(frame);
    const TImageP image             = frameReader ? frameReader->load() : TImageP();
    QJsonObject row = image ? drawingFacts(image) : QJsonObject();
    row.insert("index", index);
    row.insert("drawing", QJsonObject{{"number", frame.getNumber()},
                                      {"suffix", frame.getLetter()}});
    row.insert("result", image ? "decoded" : "corrupt");
    row.insert("message", image ? QString() : "The drawing cannot be decoded.");
    if (!image) ++corruptCount;
    if (!writeLine(output, row)) return false;
  }
  if (corruptCount > 0) {
    last.insert("result", "corrupt");
    last.insert("message",
                QString("%1 drawings cannot be decoded.").arg(corruptCount));
  }
  return writeLine(output, last);
}

// A PNG file: its container and its image, answered in the closing line.
bool decodeImageFull(int index, const QString& path, QFile& output) {
  const TFilePath file(path.toStdWString());
  QJsonObject last = closing(index, "raster", 1, "decoded", QString());
  const QString damage = containerDamage(path, "png");
  if (!damage.isEmpty()) {
    last.insert("result", "corrupt");
    last.insert("message", damage);
    return writeLine(output, last);
  }
  TImageP image;
  if (!TImageReader::load(file, image) || !image) {
    last.insert("result", "corrupt");
    last.insert("message", "The image cannot be decoded.");
    return writeLine(output, last);
  }
  const QJsonObject facts = drawingFacts(image);
  for (const QString& key : {"width", "height", "dpi_x", "dpi_y"})
    last.insert(key, facts.value(key));
  return writeLine(output, last);
}

// One file of the manifest; a native failure answers the file corrupt.
bool decodeFull(int index, const QString& path, const QString& format,
                QFile& output) {
#ifdef BUILD_UI_PORT_TESTS
  crashOnMarker(path);
#endif
  const QString levelType = format == "pli"   ? "vector"
                            : format == "tlv" ? "toonz_raster"
                                              : "raster";
  try {
    return format == "png" ? decodeImageFull(index, path, output)
                           : decodeLevelFull(index, path, format, output);
  } catch (const TException& error) {
    return writeLine(output,
                     closing(index, levelType, 0, "corrupt",
                             QString::fromStdWString(error.getMessage())));
  } catch (const std::exception& error) {
    return writeLine(output, closing(index, levelType, 0, "corrupt",
                                     QString::fromUtf8(error.what())));
  } catch (...) {
    return writeLine(output, closing(index, levelType, 0, "corrupt",
                                     "Unrecognized native error."));
  }
}

QJsonArray readManifest(Context& context) {
  QFile file(QDir(context.workspace()).filePath("manifest.json"));
  if (!file.open(QIODevice::ReadOnly) || file.size() > MaxManifestBytes)
    return {};
  return QJsonDocument::fromJson(file.readAll()).array();
}

}  // namespace

const QStringList& mediaDecodeFormats() {
  static const QStringList formats{"pli", "tlv", "png",  "tif", "tiff", "tga",
                                   "bmp", "jpg", "jpeg", "wav", "aif",  "aiff"};
  return formats;
}

int runMediaDecodeHelper(Context& context, QFile& output) {
  const QDir directory(context.workspace());
  for (const QJsonValue& value : readManifest(context)) {
    const QJsonObject entry = value.toObject();
    const QString format    = entry.value("format").toString();
    if (!mediaDecodeFormats().contains(format)) return 2;
    QJsonObject row =
        decode(directory.filePath(entry.value("file").toString()), format);
    row.insert("index", entry.value("index"));
    const QByteArray line =
        QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
    if (output.write(line) != line.size() || !output.flush()) return 2;
  }
  return 0;
}

int runMediaDecodeFullHelper(Context& context, QFile& output) {
  const QDir directory(context.workspace());
  for (const QJsonValue& value : readManifest(context)) {
    const QJsonObject entry = value.toObject();
    const QString format    = entry.value("format").toString();
    if (format != "pli" && format != "tlv" && format != "png") return 2;
    if (!decodeFull(entry.value("index").toInt(-1),
                    directory.filePath(entry.value("file").toString()), format,
                    output))
      return 2;
  }
  return 0;
}

}  // namespace GroundzeroAutomation
