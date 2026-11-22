#include "automation_audio.h"
#include "automation.h"

#include "tsound.h"

#include <QCryptographicHash>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 MaxDecodedBytes = 128LL * 1024 * 1024;
constexpr int MaxChunks          = 4096;
constexpr double MaxSeconds      = 600;
constexpr float MaxFloatSample   = 2.0f;
constexpr int HashBlock          = 64 * 1024;

[[noreturn]] void corrupt(const QString& message, QJsonObject details = {}) {
  throw Error("invalid_asset", message, details);
}

[[noreturn]] void unsupported(const QString& message,
                              QJsonObject details = {}) {
  throw Error("unsupported_format", message, details);
}

struct Chunk final {
  QByteArray id;
  qint64 body;
  qint64 length;
};

const uchar* at(const QByteArray& bytes, qint64 offset) {
  return reinterpret_cast<const uchar*>(bytes.constData()) + offset;
}

quint32 word32(const QByteArray& bytes, qint64 offset, bool bigEndian) {
  return bigEndian ? qFromBigEndian<quint32>(at(bytes, offset))
                   : qFromLittleEndian<quint32>(at(bytes, offset));
}

quint16 word16(const QByteArray& bytes, qint64 offset, bool bigEndian) {
  return bigEndian ? qFromBigEndian<quint16>(at(bytes, offset))
                   : qFromLittleEndian<quint16>(at(bytes, offset));
}

std::vector<Chunk> readChunks(const QByteArray& bytes, bool bigEndian) {
  std::vector<Chunk> result;
  const qint64 size = bytes.size();
  qint64 offset     = 12;
  while (offset < size) {
    if (size - offset < 8)
      corrupt("The audio file ends inside a chunk header.");
    if (int(result.size()) >= MaxChunks)
      corrupt("The audio file contains more than 4096 chunks.");
    const qint64 length = word32(bytes, offset + 4, bigEndian);
    const qint64 body   = offset + 8;
    if (length > size - body)
      corrupt("An audio chunk extends past the end of the file.",
              {{"chunk", QString::fromLatin1(bytes.mid(offset, 4).toHex())},
               {"offset", double(offset)}});
    result.push_back({bytes.mid(offset, 4), body, length});
    offset = body + length + (length & 1);
  }
  return result;
}

const Chunk& single(const std::vector<Chunk>& chunks, const char* id) {
  const Chunk* found = nullptr;
  for (const Chunk& chunk : chunks) {
    if (chunk.id != id) continue;
    if (found)
      corrupt(
          QString("The audio file contains more than one '%1' chunk.").arg(id));
    found = &chunk;
  }
  if (!found) corrupt(QString("The audio file has no '%1' chunk.").arg(id));
  return *found;
}

void requireLayout(const AutomationAudioInfo& info, qint64 blockAlign) {
  if (info.channels == 0) corrupt("The audio file declares zero channels.");
  if (info.channels > 2)
    unsupported("Only mono and stereo audio are admitted.",
                {{"channels", info.channels}});
  if (info.sampleRate == 0)
    corrupt("The audio file declares a zero sample rate.");
  if (info.sampleRate < 8000 || info.sampleRate > 96000)
    unsupported("Sample rates from 8000 through 96000 Hz are admitted.",
                {{"sample_rate", double(info.sampleRate)}});
  if (blockAlign == 0 || blockAlign != info.channels * info.bitsPerSample / 8)
    corrupt("The audio block alignment does not match its channels and bits.",
            {{"block_align", double(blockAlign)}});
}

// How the samples of an admitted file are stored. Int32 has no native track
// type: it is admitted only by conversion to float.
enum class SampleKind { Unsigned8, Signed, Float, Int32 };

// The rest of the KSDATAFORMAT_SUBTYPE GUID after its leading format tag.
const char ExtensibleGuidTail[] =
    "\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71";

// The format tag of a WAV fmt chunk; for WAVE_FORMAT_EXTENSIBLE, the tag of
// its subformat after the extension is checked.
int wavFormatTag(const QByteArray& bytes, const Chunk& fmt, bool& extensible) {
  const int tag = word16(bytes, fmt.body, false);
  extensible    = tag == 0xfffe;
  if (!extensible) return tag;
  if (fmt.length < 40 || word16(bytes, fmt.body + 16, false) < 22)
    corrupt(
        "A WAVE_FORMAT_EXTENSIBLE fmt chunk must hold its 22-byte "
        "extension.");
  const int valid = word16(bytes, fmt.body + 18, false);
  const int bits  = word16(bytes, fmt.body + 14, false);
  if (valid != bits)
    unsupported(
        "Extensible WAV is admitted only when every container bit is a "
        "valid sample bit.",
        {{"valid_bits_per_sample", valid}, {"bits_per_sample", bits}});
  const quint32 subformat = word32(bytes, fmt.body + 24, false);
  if ((subformat != 1 && subformat != 3) ||
      bytes.mid(fmt.body + 28, 12) != QByteArray(ExtensibleGuidTail, 12))
    unsupported(
        "Extensible WAV is admitted only with a PCM or IEEE float "
        "subformat.");
  return int(subformat);
}

SampleKind wavSampleKind(int tag, int bits) {
  if (tag != 1 && tag != 3)
    unsupported("Only PCM and IEEE float WAV encodings are admitted.",
                {{"encoding", tag}});
  if (bits == 0 || bits % 8 != 0)
    corrupt("The WAV sample size is not a whole number of bytes.",
            {{"bits_per_sample", bits}});
  if (tag == 3 && bits == 32) return SampleKind::Float;
  if (tag == 1 && bits == 8) return SampleKind::Unsigned8;
  if (tag == 1 && (bits == 16 || bits == 24)) return SampleKind::Signed;
  if (tag == 1 && bits == 32) return SampleKind::Int32;
  unsupported("This WAV sample size is not admitted.",
              {{"bits_per_sample", bits}, {"encoding", tag}});
}

SampleKind aiffSampleKind(int bits) {
  if (bits == 0 || bits % 8 != 0)
    corrupt("The AIFF sample size is not a whole number of bytes.",
            {{"bits_per_sample", bits}});
  if (bits == 8 || bits == 16 || bits == 24) return SampleKind::Signed;
  if (bits == 32) return SampleKind::Int32;
  unsupported("Only 8-, 16-, 24- and 32-bit AIFF samples are admitted.",
              {{"bits_per_sample", bits}});
}

qint64 aiffRate(const QByteArray& bytes, qint64 offset) {
  const uchar* value     = at(bytes, offset);
  const quint64 mantissa = qFromBigEndian<quint64>(value + 2);
  const int exponent     = ((value[0] & 0x7f) << 8 | value[1]) - 16383;
  if (value[0] != 0x40 || exponent < 0 || exponent > 30 || !(mantissa >> 63) ||
      (mantissa << (exponent + 1)) != 0)
    unsupported(
        "The AIFF sample rate must be a whole number of hertz from "
        "8000 through 96000.");
  return qint64(mantissa >> (63 - exponent));
}

class PcmHash final {
public:
  void add(const char* data, qint64 length) {
    while (length > 0) {
      const int part = int(std::min<qint64>(length, HashBlock));
      m_hash.addData(data, part);
      data += part;
      length -= part;
    }
  }
  QByteArray hex() const { return m_hash.result().toHex(); }

private:
  QCryptographicHash m_hash{QCryptographicHash::Sha256};
};

void addSwapped(PcmHash& hash, const char* data, qint64 length, int width) {
  QByteArray block;
  while (length > 0) {
    const qint64 part = std::min<qint64>(length, HashBlock - HashBlock % width);
    block.resize(int(part));
    for (qint64 index = 0; index < part; index += width)
      for (int byte = 0; byte < width; ++byte)
        block[int(index + byte)] = data[index + width - 1 - byte];
    hash.add(block.constData(), part);
    data += part;
    length -= part;
  }
}

void requireFloatSamples(const char* data, qint64 length) {
  for (qint64 offset = 0; offset < length; offset += 4) {
    float value = 0;
    std::memcpy(&value, data + offset, 4);
    value = qFromLittleEndian(value);
    if (!std::isfinite(value) || std::fabs(value) > MaxFloatSample)
      corrupt("Float samples must be finite and within -2.0 through 2.0.",
              {{"sample_index", double(offset / 4)}});
  }
}

// Where and how a file's samples are stored, before any conversion.
struct SampleLayout final {
  QString container;
  int channels      = 0;
  qint64 rate       = 0;
  int bits          = 0;
  SampleKind kind   = SampleKind::Signed;
  bool bigEndian    = false;
  qint64 frames     = 0;
  const char* data  = nullptr;
  qint64 dataLength = 0;
  // The file is stored as it is: plain WAV PCM or float, or plain AIFF.
  bool canonical = true;
};

AutomationAudioInfo layoutInfo(const SampleLayout& layout) {
  AutomationAudioInfo info;
  info.channels      = layout.channels;
  info.sampleRate    = layout.rate;
  info.bitsPerSample = layout.bits;
  info.sampleCount   = layout.frames;
  info.pcmBytes      = layout.dataLength;
  return info;
}

SampleLayout wavLayout(const QByteArray& bytes) {
  const auto chunks = readChunks(bytes, false);
  const Chunk& fmt  = single(chunks, "fmt ");
  const Chunk& data = single(chunks, "data");
  if (fmt.length < 16) corrupt("The WAV fmt chunk is shorter than 16 bytes.");
  SampleLayout layout;
  bool extensible    = false;
  const int tag      = wavFormatTag(bytes, fmt, extensible);
  layout.channels    = word16(bytes, fmt.body + 2, false);
  layout.rate        = word32(bytes, fmt.body + 4, false);
  layout.bits        = word16(bytes, fmt.body + 14, false);
  layout.kind        = wavSampleKind(tag, layout.bits);
  layout.container   = extensible ? "wav_extensible" : "wav";
  layout.canonical   = !extensible && layout.kind != SampleKind::Int32;
  const qint64 align = word16(bytes, fmt.body + 12, false);
  requireLayout(layoutInfo(layout), align);
  if (data.length == 0 || data.length % align != 0)
    corrupt("WAV sample data must contain a nonzero whole number of frames.",
            {{"data_bytes", double(data.length)}});
  layout.dataLength = data.length;
  layout.frames     = data.length / align;
  layout.data       = bytes.constData() + data.body;
  return layout;
}

// AIFC admits uncompressed big-endian (NONE), little-endian (sowt) and
// big-endian float (fl32) samples.
void aifcCompression(const QByteArray& bytes, const Chunk& comm,
                     SampleLayout& layout) {
  const QByteArray type = bytes.mid(comm.body + 18, 4);
  if (type == "sowt") {
    layout.bigEndian = false;
  } else if (type == "fl32" || type == "FL32") {
    if (layout.bits != 32)
      corrupt("AIFC fl32 samples must be 32 bits.",
              {{"bits_per_sample", layout.bits}});
    layout.kind = SampleKind::Float;
  } else if (type != "NONE") {
    unsupported(
        "Only uncompressed AIFC (NONE, sowt or fl32) is admitted; use WAV.",
        {{"compression", QString::fromLatin1(type.toHex())}});
  }
}

SampleKind aifcSampleKind(int bits) {
  if (bits == 0 || bits % 8 != 0 || bits > 32)
    unsupported("AIFC samples of 8, 16, 24 or 32 bits are admitted.",
                {{"bits_per_sample", bits}});
  return bits == 32 ? SampleKind::Int32 : SampleKind::Signed;
}

SampleLayout aiffLayout(const QByteArray& bytes, bool aifc) {
  const auto chunks = readChunks(bytes, true);
  const Chunk& comm = single(chunks, "COMM");
  const Chunk& ssnd = single(chunks, "SSND");
  if (!aifc && comm.length != 18)
    corrupt("The AIFF COMM chunk must contain exactly 18 bytes.");
  if (aifc && comm.length < 22)
    corrupt("The AIFC COMM chunk is shorter than 22 bytes.");
  SampleLayout layout;
  layout.container = aifc ? "aifc" : "aiff";
  layout.bigEndian = true;
  layout.channels  = word16(bytes, comm.body, true);
  layout.bits      = word16(bytes, comm.body + 6, true);
  layout.rate      = aiffRate(bytes, comm.body + 8);
  layout.kind =
      aifc ? aifcSampleKind(layout.bits) : aiffSampleKind(layout.bits);
  if (aifc) aifcCompression(bytes, comm, layout);
  layout.canonical   = !aifc && layout.kind != SampleKind::Int32;
  const qint64 align = qint64(layout.channels) * layout.bits / 8;
  requireLayout(layoutInfo(layout), align);
  layout.frames     = word32(bytes, comm.body + 2, true);
  layout.dataLength = layout.frames * align;
  if (layout.frames == 0) corrupt("The AIFF file declares zero frames.");
  if (ssnd.length < 8) corrupt("The AIFF SSND chunk is shorter than 8 bytes.");
  const qint64 offset = word32(bytes, ssnd.body, true);
  if (offset > ssnd.length - 8 || ssnd.length - 8 - offset != layout.dataLength)
    corrupt("AIFF sample data must hold exactly the declared frame count.",
            {{"frames", double(layout.frames)}});
  layout.data = bytes.constData() + ssnd.body + 8 + offset;
  return layout;
}

int nativeSampleType(SampleKind kind) {
  if (kind == SampleKind::Unsigned8) return TSound::UINT;
  if (kind == SampleKind::Signed) return TSound::INT;
  return TSound::FLOAT;
}

// A file stored as it is: its samples hashed in the native reader's
// little-endian order.
AutomationAudioInfo storedInfo(const SampleLayout& layout) {
  AutomationAudioInfo info = layoutInfo(layout);
  info.container           = layout.container;
  info.sampleType          = nativeSampleType(layout.kind);
  if (layout.kind == SampleKind::Float)
    requireFloatSamples(layout.data, layout.dataLength);
  PcmHash hash;
  if (layout.bigEndian && layout.bits > 8)
    addSwapped(hash, layout.data, layout.dataLength, layout.bits / 8);
  else
    hash.add(layout.data, layout.dataLength);
  info.pcmSha256 = hash.hex();
  return info;
}

// ---------------------------------------------------------------------------
// Canonical files for the wider formats: the same PCM in a plain WAV, or in a
// plain AIFF for signed 8-bit samples, which WAV stores unsigned.

QByteArray littleEndianSamples(const SampleLayout& layout) {
  QByteArray pcm(layout.data, int(layout.dataLength));
  const int width = layout.bits / 8;
  if (layout.bigEndian && width > 1)
    for (qint64 index = 0; index < pcm.size(); index += width)
      std::reverse(pcm.begin() + index, pcm.begin() + index + width);
  return pcm;
}

// Each sample x becomes float(x / 2^31); lossy when one does not convert back.
QByteArray int32ToFloat(const QByteArray& pcm, bool& lossy) {
  QByteArray result(pcm.size(), Qt::Uninitialized);
  lossy = false;
  for (qint64 offset = 0; offset < pcm.size(); offset += 4) {
    const qint32 sample = qFromLittleEndian<qint32>(pcm.constData() + offset);
    const float value   = float(double(sample) / 2147483648.0);
    if (double(value) * 2147483648.0 != double(sample)) lossy = true;
    qToLittleEndian(value, result.data() + offset);
  }
  return result;
}

template <class T>
QByteArray littleEndian(T value) {
  QByteArray result(int(sizeof(T)), Qt::Uninitialized);
  qToLittleEndian(value, result.data());
  return result;
}

template <class T>
QByteArray bigEndian(T value) {
  QByteArray result(int(sizeof(T)), Qt::Uninitialized);
  qToBigEndian(value, result.data());
  return result;
}

QByteArray canonicalWav(quint16 tag, const AutomationAudioInfo& info,
                        const QByteArray& pcm) {
  const quint16 align = quint16(info.channels * info.bitsPerSample / 8);
  QByteArray body     = "WAVEfmt ";
  body += littleEndian<quint32>(16) + littleEndian(tag) +
          littleEndian(quint16(info.channels)) +
          littleEndian(quint32(info.sampleRate)) +
          littleEndian(quint32(info.sampleRate * align)) + littleEndian(align) +
          littleEndian(quint16(info.bitsPerSample));
  body += "data" + littleEndian(quint32(pcm.size())) + pcm;
  if (pcm.size() % 2) body += '\0';
  return "RIFF" + littleEndian(quint32(body.size())) + body;
}

QByteArray extendedRate(qint64 rate) {
  int exponent = 31;
  while (!(quint64(rate) & (quint64(1) << exponent))) --exponent;
  return bigEndian(quint16(16383 + exponent)) +
         bigEndian(quint64(rate) << (63 - exponent));
}

QByteArray canonicalAiff(const AutomationAudioInfo& info,
                         const QByteArray& pcm) {
  QByteArray body = "AIFFCOMM";
  body += bigEndian<quint32>(18) + bigEndian(quint16(info.channels)) +
          bigEndian(quint32(info.sampleCount)) +
          bigEndian(quint16(info.bitsPerSample)) +
          extendedRate(info.sampleRate);
  body += "SSND" + bigEndian(quint32(8 + pcm.size())) + bigEndian<quint32>(0) +
          bigEndian<quint32>(0) + pcm;
  if (body.size() % 2) body += '\0';
  return "FORM" + bigEndian(quint32(body.size())) + body;
}

AutomationAudioInfo canonicalInfo(const SampleLayout& layout) {
  AutomationAudioInfo info = layoutInfo(layout);
  info.sourceContainer     = layout.container;
  QByteArray pcm           = littleEndianSamples(layout);
  if (layout.kind == SampleKind::Int32) {
    pcm             = int32ToFloat(pcm, info.lossy);
    info.conversion = "int32_to_float32";
  }
  info.sampleType = nativeSampleType(layout.kind);
  if (info.sampleType == TSound::FLOAT)
    requireFloatSamples(pcm.constData(), pcm.size());
  // Only AIFF stores signed 8-bit samples natively.
  const bool signed8 = layout.bits == 8 && info.sampleType == TSound::INT;
  const quint16 tag  = info.sampleType == TSound::FLOAT ? 3 : 1;
  info.container     = signed8 ? "aiff" : "wav";
  info.canonical =
      signed8 ? canonicalAiff(info, pcm) : canonicalWav(tag, info, pcm);
  PcmHash hash;
  hash.add(pcm.constData(), pcm.size());
  info.pcmSha256 = hash.hex();
  return info;
}

void requireSourceLimits(const AutomationAudioInfo& info) {
  if (info.pcmBytes > MaxDecodedBytes)
    throw Error("resource_limit", "Decoded audio exceeds 128 MiB.",
                {{"decoded_bytes", double(info.pcmBytes)}});
  if (double(info.sampleCount) / info.sampleRate > MaxSeconds)
    throw Error("resource_limit", "Audio sources are limited to 600 seconds.",
                {{"sample_count", double(info.sampleCount)}});
}

}  // namespace

AutomationAudioInfo parseAutomationAudio(const QByteArray& bytes) {
  if (bytes.size() > AutomationAudioFileBytes)
    throw Error("resource_limit", "Audio source files are limited to 160 MiB.");
  if (bytes.size() < 12) corrupt("The audio file is too short.");
  const QByteArray form = bytes.left(4);
  const QByteArray type = bytes.mid(8, 4);
  SampleLayout layout;
  // The native readers ignore the RIFF/FORM size (the native WAV writer stores
  // it four bytes short) and read chunks up to the end of the file, as here.
  if (form == "RIFF" && type == "WAVE") {
    layout = wavLayout(bytes);
  } else if (form == "FORM" && (type == "AIFF" || type == "AIFC")) {
    layout = aiffLayout(bytes, type == "AIFC");
  } else {
    unsupported(
        "Only RIFF/WAVE and FORM/AIFF or AIFC audio files are admitted.");
  }
  requireSourceLimits(layoutInfo(layout));
  return layout.canonical ? storedInfo(layout) : canonicalInfo(layout);
}

QByteArray automationTrackSha256(const TSoundTrackP& track) {
  PcmHash hash;
  hash.add(reinterpret_cast<const char*>(track->getRawData()),
           qint64(track->getSampleCount()) * track->getSampleSize());
  return hash.hex();
}

}  // namespace GroundzeroAutomation
