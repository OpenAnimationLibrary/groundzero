#include "automation_intake.h"

#include "tcolorstyles.h"
#include "tiio.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "tproperty.h"
#include "tsimplecolorstyles.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <random>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("intake: " + message);
}

quint32 crc32(const QByteArray& bytes) {
  quint32 crc = 0xffffffffu;
  for (const char byte : bytes) {
    crc ^= static_cast<unsigned char>(byte);
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

QByteArray bigEndian(quint32 value) {
  QByteArray bytes(4, '\0');
  for (int index = 0; index < 4; ++index)
    bytes[index] = char((value >> (24 - 8 * index)) & 0xff);
  return bytes;
}

QByteArray chunk(const QByteArray& type, const QByteArray& data) {
  return bigEndian(quint32(data.size())) + type + data +
         bigEndian(crc32(type + data));
}

QByteArray encoded(const QImage& image) {
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  require(image.save(&buffer, "PNG"), "Qt cannot encode a fixture PNG");
  return bytes;
}

// Put a chunk right after IHDR (offset 33), where ancillary chunks may go.
QByteArray withChunk(const QByteArray& png, const QByteArray& type,
                     const QByteArray& data) {
  return png.left(33) + chunk(type, data) + png.mid(33);
}

QImage decoded(const QByteArray& png) {
  QImage image;
  require(image.loadFromData(png, "PNG"), "Qt cannot decode a fixture PNG");
  return image.convertToFormat(QImage::Format_ARGB32);
}

QImage gradient(QImage::Format format) {
  QImage image(5, 3, QImage::Format_ARGB32);
  for (int y = 0; y < 3; ++y)
    for (int x = 0; x < 5; ++x)
      image.setPixel(x, y, qRgba(40 * x, 80 * y, 200, 255 - 50 * x));
  return image.convertToFormat(format);
}

void testPixelFormats() {
  const struct {
    QImage::Format format;
    const char* pixel;
    const char* alpha;
  } cases[] = {{QImage::Format_ARGB32, "rgba8", "channel"},
               {QImage::Format_RGB32, "rgb8", "none"},
               {QImage::Format_Grayscale8, "grey8", "none"},
               {QImage::Format_Grayscale16, "grey16", "none"},
               {QImage::Format_RGBA64, "rgba16", "channel"},
               {QImage::Format_Indexed8, "indexed8", "none"}};
  for (const auto& test : cases) {
    QImage image = gradient(test.format);
    if (test.format == QImage::Format_Indexed8)
      image =
          gradient(QImage::Format_RGB32)
              .convertToFormat(QImage::Format_Indexed8, Qt::ThresholdDither);
    const ImageHeader header = readImageHeader(encoded(image), "a.png");
    require(header.valid && header.width == 5 && header.height == 3,
            std::string("size of ") + test.pixel);
    require(header.pixelFormat() == test.pixel,
            std::string("pixel format ") + test.pixel + " read as " +
                header.pixelFormat().toStdString());
    require(header.alpha == test.alpha || QString(test.pixel) == "indexed8",
            std::string("alpha of ") + test.pixel);
  }
}

void testAncillaryChunks() {
  QImage image = gradient(QImage::Format_RGB32);
  image.setDotsPerMeterX(11811);
  image.setDotsPerMeterY(5906);
  const QByteArray png     = encoded(image);
  const ImageHeader header = readImageHeader(png, "a.png");
  require(header.dpiKnown && qAbs(header.dpiX - 299.9994) < 1e-9 &&
              qAbs(header.dpiY - 150.0124) < 1e-9,
          "pHYs density in dots per inch");
  const QByteArray gamma = withChunk(png, "gAMA", bigEndian(100000));
  const ImageHeader tagged =
      readImageHeader(withChunk(gamma, "tRNS", QByteArray(6, '\0')), "a.png");
  require(tagged.colorMetadata == QStringList{"gamma"}, "gAMA reported");
  require(tagged.alpha == "transparency_chunk", "tRNS reported as alpha");
  // Probe IP-2: the decoder applies no gamma, so the pixels are the file's.
  require(decoded(gamma) == decoded(png), "gAMA changes no decoded pixel");
  // Probe IP-2: a tRNS key colour decodes as transparent.
  QImage black(2, 1, QImage::Format_RGB32);
  black.fill(Qt::black);
  black.setPixel(1, 0, qRgb(255, 255, 255));
  const QImage keyed =
      decoded(withChunk(encoded(black), "tRNS", QByteArray(6, '\0')));
  require(qAlpha(keyed.pixel(0, 0)) == 0 && qAlpha(keyed.pixel(1, 0)) == 255,
          "tRNS key colour decodes as transparent");
}

void testMalformedHeaders() {
  const QByteArray png = encoded(gradient(QImage::Format_ARGB32));
  require(readImageHeader(png.left(20), "a.png").problem == "missing_ihdr",
          "truncated header");
  QByteArray depth = png;
  depth[24]        = 3;
  require(readImageHeader(depth, "a.png").problem == "invalid_ihdr",
          "depth 3 is not a PNG depth");
  std::mt19937 random(20261119);
  std::uniform_int_distribution<int> offset(0, 64), byte(0, 255);
  for (int round = 0; round < 4000; ++round) {
    QByteArray mutated = png;
    for (int count = 0; count < 3; ++count)
      mutated[offset(random) % mutated.size()] = char(byte(random));
    const ImageHeader header =
        readImageHeader(mutated.left(offset(random) + 8), "a.png");
    require(!header.valid || (header.width > 0 && header.height > 0 &&
                              !header.pixelFormat().isEmpty()),
            "a mutated header is either refused or well formed");
  }
}

// The non-PNG header readers on mutated input: refused or well formed, and
// never reading past what they were given.
void testOtherHeaderReaders() {
  QByteArray bmp, jpeg;
  {
    QBuffer buffer(&bmp);
    buffer.open(QIODevice::WriteOnly);
    require(gradient(QImage::Format_RGB32).save(&buffer, "BMP"), "BMP fixture");
  }
  {
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    require(gradient(QImage::Format_RGB32).save(&buffer, "JPG"),
            "JPEG fixture");
  }
  const QByteArray tga =
      QByteArray::fromHex("000002000000000000000000050003002008") +
      QByteArray(5 * 3 * 4, '\x7f');
  const ImageHeader bmpHeader = readImageHeader(bmp, "a.bmp");
  require(bmpHeader.valid && bmpHeader.width == 5 && bmpHeader.height == 3,
          "BMP header size");
  const ImageHeader jpegHeader = readImageHeader(jpeg, "a.jpg");
  require(jpegHeader.valid && jpegHeader.width == 5 &&
              jpegHeader.pixelFormat() == "rgb8",
          "JPEG frame header");
  const ImageHeader tgaHeader = readImageHeader(tga, "a.tga");
  require(
      tgaHeader.valid && tgaHeader.width == 5 && tgaHeader.alpha == "channel",
      "TGA header");
  require(readImageHeader(tga.left(40), "a.tga").problem == "truncated_pixels",
          "a TGA without all its pixels is refused");
  require(readImageHeader(jpeg.left(jpeg.size() - 2), "a.jpg").problem ==
              "truncated_data",
          "a JPEG without its end marker is refused");
  std::mt19937 random(20261120);
  std::uniform_int_distribution<int> byte(0, 255);
  for (const auto& sample : {std::make_pair(bmp, QString("a.bmp")),
                             std::make_pair(jpeg, QString("a.jpg")),
                             std::make_pair(tga, QString("a.tga"))})
    for (int round = 0; round < 3000; ++round) {
      QByteArray mutated = sample.first;
      std::uniform_int_distribution<int> at(0, mutated.size() - 1);
      for (int count = 0; count < 3; ++count)
        mutated[at(random)] = char(byte(random));
      const ImageHeader header =
          readImageHeader(mutated.left(at(random) + 1), sample.second);
      require(!header.valid || (header.width > 0 && header.height > 0),
              "a mutated header is refused or well formed");
    }
}

void testSignatures() {
  const struct {
    QByteArray head;
    const char* name;
    const char* format;
  } cases[] = {
      {QByteArray::fromHex("ffd8ffe000104a464946"), "a.jpg", "jpeg"},
      {QByteArray::fromHex("49492a0008000000"), "a.tif", "tiff"},
      {QByteArray::fromHex("4d4d002a00000008"), "a.tif", "tiff"},
      {"GIF89a", "a.gif", "gif"},
      {"BMF", "a.bmp", "bmp"},
      {QByteArray::fromHex("524946461000000057454250"), "a.webp", "webp"},
      {"8BPS", "a.psd", "psd"},
      {QByteArray::fromHex("762f310102000000"), "a.exr", "exr"},
      {QByteArray::fromHex("0000001c667479706d703432"), "a.mp4", "mp4"},
      {"<?xml version=\"1.0\"?>\n<svg xmlns=\"x\"/>", "a.svg", "svg"},
      {"anything", "a.tga", "tga"},
      {"anything", "a.dat", "unknown"}};
  for (const auto& test : cases)
    require(readImageHeader(test.head, test.name).format == test.format,
            std::string("signature of ") + test.format);
}

QByteArray bigEndian16(quint16 value) {
  QByteArray bytes(2, '\0');
  bytes[0] = char(value >> 8);
  bytes[1] = char(value & 0xff);
  return bytes;
}

// The 26 bytes the PSD specification fixes at the start of every file.
QByteArray psdHeader(int version, int channels, int rows, int cols, int depth,
                     int mode) {
  return QByteArray("8BPS") + bigEndian16(quint16(version)) +
         QByteArray(6, '\0') + bigEndian16(quint16(channels)) +
         bigEndian(quint32(rows)) + bigEndian(quint32(cols)) +
         bigEndian16(quint16(depth)) + bigEndian16(quint16(mode));
}

// A PSD is read from its fixed header alone: pixel layout, alpha and what the
// native reader cannot decode are named without parsing the layer table.
void testPsdHeaders() {
  const ImageHeader rgba =
      readImageHeader(psdHeader(1, 4, 6, 8, 8, 3), "a.psd");
  require(rgba.valid && rgba.unsupported.isEmpty(), "an RGBA PSD is valid");
  require(rgba.width == 8 && rgba.height == 6 && rgba.bitDepth == 8,
          "the PSD size and depth are the header's");
  require(rgba.pixelFormat() == "rgba8" && rgba.alpha == "channel",
          "four channels of an RGB PSD are RGBA");
  require(!rgba.dpiKnown, "a PSD header carries no density");
  const ImageHeader deep =
      readImageHeader(psdHeader(1, 3, 6, 8, 16, 3), "a.psd");
  require(deep.pixelFormat() == "rgb16" && deep.alpha == "none",
          "three 16-bit channels are rgb16 without alpha");
  const ImageHeader grey =
      readImageHeader(psdHeader(1, 2, 6, 8, 8, 1), "a.psd");
  require(grey.pixelFormat() == "grey_alpha8", "greyscale with alpha");
  const struct {
    QByteArray head;
    const char* unsupported;
  } refused[] = {{psdHeader(2, 3, 6, 8, 8, 3), "psb_large_document"},
                 {psdHeader(1, 4, 6, 8, 8, 4), "psd_color_mode"},
                 {psdHeader(1, 3, 6, 8, 8, 2), "psd_color_mode"},
                 {psdHeader(1, 3, 6, 8, 32, 3), "psd_depth"},
                 {psdHeader(1, 1, 6, 8, 1, 0), "psd_color_mode"}};
  for (const auto& test : refused) {
    const ImageHeader header = readImageHeader(test.head, "a.psd");
    require(header.valid && header.unsupported == test.unsupported,
            std::string("a PSD is refused as ") + test.unsupported);
  }
  const QByteArray broken[] = {
      QByteArray("8BPS\0\1\0\0", 8), psdHeader(3, 3, 6, 8, 8, 3),
      psdHeader(1, 0, 6, 8, 8, 3),   psdHeader(1, 3, 0, 8, 8, 3),
      psdHeader(1, 3, 6, 8, 7, 3),   psdHeader(1, 3, 6, 8, 8, 12)};
  for (const QByteArray& head : broken)
    require(!readImageHeader(head, "a.psd").valid,
            "a malformed PSD header is not valid");
  require(storedExtension("psd") == "png" && decoderExtension("psd") == "psd" &&
              storedExtension("tiff") == "tif",
          "a PSD is kept as a PNG copy; every other format keeps its own");
}

void testSequenceNames() {
  require(parseSequenceName("shot.0007.png", "shot", "png").number == 7,
          "padded frame");
  require(parseSequenceName("shot.0007.png", "shot", "png").digits == 4,
          "padding width");
  require(parseSequenceName("shot.12.png", "shot", "png").matches,
          "short frame");
  for (const char* refused :
       {"shot.png", "shot..png", "shot.0000.png", "shot.1234567.png",
        "shot.12a.png", "shot.0001.PNG", "shots.0001.png", "shot_0001.png"})
    require(!parseSequenceName(refused, "shot", "png").matches,
            std::string("not a member: ") + refused);
  require(parseSequenceName("a.b.0003.png", "a.b", "png").number == 3,
          "a dotted prefix");
}

// Probe IP-1: which paddings the native dotted level path names exactly.
void testNativeSequencePath() {
  for (const auto* name : {L"level-1.tlv", L"level_2.tlv", L"ink-test.tlv",
                           L"old_scene.pli"}) {
    const TFilePath path(name);
    require(path.withNoFrame() == path, "preserve literal level suffixes");
  }
  require(TFilePath(L"level-1.tlv").withNoFrame().withType("tpl") ==
              TFilePath(L"level-1.tpl"),
          "TLV palette keeps the full level name");
  require(TFilePath(L"shot-0006.png").withFrame(TFrameId(7, QString(), 4)) ==
              TFilePath(L"shot-0007.png"),
          "preserve hyphenated image sequences");

  const TFilePath level(L"/sources/shot..png");
  const struct {
    int number;
    int padding;
    const char* name;
  } cases[] = {{7, 4, "shot.0007.png"},
               {12, 4, "shot.0012.png"},
               {12345, 4, "shot.12345.png"},
               {7, 3, "shot.007.png"},
               {7, 6, "shot.000007.png"}};
  for (const auto& test : cases) {
    const QString name = QString::fromStdWString(
        level.withFrame(TFrameId(test.number, QString(), test.padding))
            .withoutParentDir()
            .getWideString());
    require(name == test.name, std::string("native frame name ") + test.name +
                                   " came out as " + name.toStdString());
  }
}

// Probe IP-3: the native SVG writer on a solid-style drawing writes vector
// paths only, without an OpenGL context.
void testSvgWriter() {
  TPaletteP palette = new TPalette();
  const int style   = palette->getPage(0)->addStyle(TPixel32(10, 20, 30, 255));
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette.getPointer());
  std::vector<TThickPoint> points{TThickPoint(0, 0, 2), TThickPoint(5, 5, 2),
                                  TThickPoint(10, 0.25, 2)};
  TStroke* stroke = new TStroke(points);
  stroke->setStyle(style);
  image->addStroke(stroke);
  QTemporaryDir directory;
  require(directory.isValid(), "temporary directory");
  const QString path = directory.filePath("probe.svg");
  {
    std::unique_ptr<TPropertyGroup> properties(
        Tiio::makeWriterProperties("svg"));
    dynamic_cast<TEnumProperty*>(properties->getProperty("Stroke Mode"))
        ->setValue(L"Outline");
    TLevelWriterP writer(TFilePath(path.toStdWString()), properties.get());
    writer->getFrameWriter(TFrameId(TFrameId::NO_FRAME))->save(TImageP(image));
  }
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "the SVG writer wrote no file");
  const QByteArray text = file.readAll();
  require(text.contains("<path") && !text.contains("<image"),
          "solid strokes are written as vector paths");
  require(text.contains("fill:rgb(10,20,30)"), "the style colour is kept");
  const QString svg = QString::fromUtf8(text);
  const QRegularExpression pathData(R"svg(\sd="([^"]+)")svg");
  const QRegularExpression coordinate(R"(-?\d+\.\d{4}(?=[,\s]|$))");
  auto paths = pathData.globalMatch(svg);
  require(paths.hasNext(), "the SVG contains path coordinates");
  while (paths.hasNext()) {
    QString data = paths.next().captured(1);
    require(data.contains(coordinate), "the path contains a coordinate");
    data.remove(coordinate);
    require(!data.contains(QRegularExpression(R"(\d)")),
            "all path coordinates use four decimal places");
  }
}

}  // namespace

void runAutomationIntakeTests(Context&) {
  testPixelFormats();
  testAncillaryChunks();
  testMalformedHeaders();
  testSignatures();
  testOtherHeaderReaders();
  testPsdHeaders();
  testSequenceNames();
  testNativeSequencePath();
  testSvgWriter();
}

}  // namespace GroundzeroAutomation
