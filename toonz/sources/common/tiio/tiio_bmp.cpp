#ifdef _MSC_VER
#pragma warning(disable : 4996)
#endif

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tiio_bmp.h"
// #include "bmp/filebmp.h"
#include "tpixel.h"
#include "tpixelgr.h"
#include "tproperty.h"
#include "timage_io.h"
//#include "tconvert.h"
#include <stdio.h>

//=========================================================

namespace {

//=========================================================

typedef struct {
  UINT bfSize;
  UINT bfOffBits;
  UINT biSize;
  UINT biWidth;
  UINT biHeight;
  UINT biPlanes;
  UINT biBitCount;
  UINT biCompression;
  UINT biSizeImage;
  UINT biXPelsPerMeter;
  UINT biYPelsPerMeter;
  UINT biClrUsed;
  UINT biClrImportant;
  UINT biFilesize;
  UINT biPad;

} BMP_HEADER;

// Sizes of the bitmap info header: the OS/2 1.x core header, and the Windows
// header with its larger forms (the 52 and 56 byte ones, V4 and V5), and the
// OS/2 2.x one. Each larger one begins with the 40 bytes of the Windows one.
const int BMP_CORE_SIZE = 12;
const int BMP_WIN_SIZE  = 40;
const int BMP_OS2_SIZE  = 64;

const int BMP_BI_RGB       = 0;
const int BMP_BI_RLE8      = 1;
const int BMP_BI_RLE4      = 2;
const int BMP_BI_BITFIELDS = 3;

bool isWindowsInfoHeaderSize(UINT size) {
  switch (size) {
  case BMP_WIN_SIZE:
  case 52:
  case 56:
  case BMP_OS2_SIZE:
  case 108:
  case 124:
    return true;
  default:
    return false;
  }
}

//=========================================================

UINT getshort(FILE *fp) {
  int c = getc(fp), c1 = getc(fp);

  return ((UINT)c) + (((UINT)c1) << 8);
}

//---------------------------------------------------------

UINT getint(FILE *fp) {
  int c = getc(fp), c1 = getc(fp), c2 = getc(fp), c3 = getc(fp);

  return (((UINT)c) << 0) + (((UINT)c1) << 8) + (((UINT)c2) << 16) +
         (((UINT)c3) << 24);
}

//---------------------------------------------------------

void putshort(FILE *fp, int i) {
  int c = (((UINT)i)) & 0xff, c1 = (((UINT)i) >> 8) & 0xff;

  putc(c, fp);
  putc(c1, fp);
}

//---------------------------------------------------------

void putint(FILE *fp, int i) {
  int c = ((UINT)i) & 0xff, c1 = (((UINT)i) >> 8) & 0xff,
      c2 = (((UINT)i) >> 16) & 0xff, c3 = (((UINT)i) >> 24) & 0xff;

  putc(c, fp);
  putc(c1, fp);
  putc(c2, fp);
  putc(c3, fp);
}

//=========================================================

}  // namespace

//=========================================================

class BmpReader final : public Tiio::Reader {
  FILE *m_chan;
  BMP_HEADER m_header;
  char *m_line;
  int m_lineSize;
  std::unique_ptr<TPixel[]> m_cmap;
  bool m_corrupted;
  typedef int (BmpReader::*ReadLineMethod)(char *buffer, int x0, int x1,
                                           int shrink);
  ReadLineMethod m_readLineMethod;
  // A negative height marks rows stored from the top of the image down.
  bool m_topDown = false;
  // Run-length coded rows: the bits of a pixel (4 or 8), the palette indices of
  // the row being decoded, the blank rows and the start column a delta left
  // before the next row, and whether the end of the bitmap was met.
  int m_rleBits       = 8;
  int m_rleBlankRows  = 0;
  int m_rleColumn     = 0;
  bool m_rleDone      = false;
  std::vector<unsigned char> m_rleRow;

public:
  BmpReader();
  ~BmpReader();

  void open(FILE *file) override;

  int readNoLine(char *buffer, int x0, int x1, int shrink);

  void skipBytes(int count) {
    // fseek(m_chan, count, SEEK_CUR);	//inefficiente se count è piccolo
    for (int i = 0; i < count; i++) {
      getc(m_chan);
    }
  }

  int read1Line(char *buffer, int x0, int x1, int shrink);
  int read4Line(char *buffer, int x0, int x1, int shrink);
  int read8Line(char *buffer, int x0, int x1, int shrink);
  int readRleLine(char *buffer, int x0, int x1, int shrink);
  int read16m555Line(char *buffer, int x0, int x1, int shrink);
  int read16m565Line(char *buffer, int x0, int x1, int shrink);
  int read24Line(char *buffer, int x0, int x1, int shrink);
  int read32Line(char *buffer, int x0, int x1, int shrink);

  void readLine(char *buffer, int x0, int x1, int shrink) override;
  int skipLines(int lineCount) override {
    if (m_readLineMethod == &BmpReader::readRleLine) {
      // coded rows have no fixed size: decode and drop them
      for (int i = 0; i < lineCount; i++) decodeRleRow();
      return lineCount;
    }
    fseek(m_chan, lineCount * m_lineSize, SEEK_CUR);
    return lineCount;
  }
  Tiio::RowOrder getRowOrder() const override {
    return m_topDown ? Tiio::TOP2BOTTOM : Tiio::BOTTOM2TOP;
  }

private:
  void readHeader();
  void decodeRleRow();
};

//---------------------------------------------------------

BmpReader::BmpReader()
    : m_chan(0), m_corrupted(false), m_readLineMethod(&BmpReader::readNoLine) {
  memset(&m_header, 0, sizeof m_header);
}

//---------------------------------------------------------

BmpReader::~BmpReader() {}

//---------------------------------------------------------

void BmpReader::open(FILE *file) {
  m_chan = file;
  readHeader();
}

//---------------------------------------------------------

void BmpReader::readHeader() {
  if (!m_chan) return;

  fseek(m_chan, 0L, SEEK_END);
  m_header.biFilesize = ftell(m_chan);
  fseek(m_chan, 0L, 0);

  /* read the file type (first two bytes) */
  char signature[2];
  signature[0] = fgetc(m_chan);
  signature[1] = fgetc(m_chan);
  if (signature[0] != 'B' || signature[1] != 'M') {
    m_corrupted = true;
    return;
  }

  m_header.bfSize = getint(m_chan);

  /* reserved and ignored */
  getshort(m_chan);
  getshort(m_chan);

  m_header.bfOffBits = getint(m_chan);
  m_header.biSize    = getint(m_chan);

  // The channel masks of a bit-field bitmap: in the header from 52 bytes on,
  // after the 40 byte header otherwise.
  UINT bitMasks[3]   = {0, 0, 0};
  bool masksInHeader = false;

  if (isWindowsInfoHeaderSize(m_header.biSize)) {
    m_header.biWidth         = getint(m_chan);
    m_header.biHeight        = getint(m_chan);
    m_header.biPlanes        = getshort(m_chan);
    m_header.biBitCount      = getshort(m_chan);
    m_header.biCompression   = getint(m_chan);
    m_header.biSizeImage     = getint(m_chan);
    m_header.biXPelsPerMeter = getint(m_chan);
    m_header.biYPelsPerMeter = getint(m_chan);
    m_header.biClrUsed       = getint(m_chan);
    m_header.biClrImportant  = getint(m_chan);

    // The colour table and the pixels follow the whole header, not the first
    // 40 bytes of it.
    int extension = int(m_header.biSize) - BMP_WIN_SIZE;
    if (extension >= 12 && m_header.biSize != BMP_OS2_SIZE &&
        m_header.biCompression == BMP_BI_BITFIELDS) {
      for (UINT &mask : bitMasks) mask = getint(m_chan);
      masksInHeader = true;
      extension -= 12;
    }
    skipBytes(extension);
  } else if ((int)m_header.biSize == BMP_CORE_SIZE) {
    // old bitmap format
    m_header.biWidth    = getshort(m_chan);
    m_header.biHeight   = getshort(m_chan);
    m_header.biPlanes   = getshort(m_chan);
    m_header.biBitCount = getshort(m_chan);

    /* Not in old versions so have to compute them */
    m_header.biSizeImage =
        (((m_header.biPlanes * m_header.biBitCount * m_header.biWidth) + 31) /
         32) *
        4 * m_header.biHeight;

    m_header.biCompression   = BMP_BI_RGB;
    m_header.biXPelsPerMeter = 0;
    m_header.biYPelsPerMeter = 0;
    m_header.biClrUsed       = 0;
    m_header.biClrImportant  = 0;
  } else {
    throw TImageException(TFilePath(),
                          "Invalid BMP: unsupported header size " +
                              std::to_string(m_header.biSize));
  }
  m_header.biPad = 0;

  m_info.m_lx = m_header.biWidth;
  // The height is signed: a negative one is a top-down bitmap. The most
  // negative value has no positive counterpart and leaves the image empty.
  const std::int32_t height = std::int32_t(m_header.biHeight);
  m_topDown                 = height < 0;
  m_info.m_ly = height >= 0 ? height : (height == INT32_MIN ? 0 : -height);
  // Top-down bitmaps are never compressed, and the bytes of a compressed one
  // could not be told from rows.
  if (m_topDown && m_header.biCompression != BMP_BI_RGB &&
      m_header.biCompression != BMP_BI_BITFIELDS)
    throw TImageException(TFilePath(),
                          "Invalid BMP: a top-down bitmap is compressed");

  /*
BMP_HEADER *hd = m_header;
if ((int)hd->biSize != BMP_WIN_OS2_OLD)
{
// skip ahead to colormap, using biSize
int c = hd->biSize - 40;  // 40 bytes read from biSize to biClrImportant
for (int i=0; i<c; i++) getc(m_chan);
hd->biPad = hd->bfOffBits - (hd->biSize + 14);
}
else
hd->biPad = 0;
*/

  // load up colormap, if any. A palette holds at most 2^biBitCount entries
  // (2 / 16 / 256 for 1 / 4 / 8-bit); reject a file claiming more so a bogus
  // biClrUsed cannot overflow the fixed buffer or leave the stream past the
  // real palette.
  bool greyPalette = true;
  if (m_header.biBitCount == 1 || m_header.biBitCount == 4 ||
      m_header.biBitCount == 8) {
    const UINT maxColorCount = 1u << m_header.biBitCount;
    const UINT cmaplen =
        m_header.biClrUsed ? m_header.biClrUsed : maxColorCount;

    if (cmaplen > maxColorCount)
      throw TImageException(TFilePath(), "Invalid BMP color map size");

    // An entry is blue, green, red and a reserved byte, but three bytes in
    // the colour table of the OS/2 core header.
    const bool threeByteEntries = m_header.biSize == BMP_CORE_SIZE;
    m_cmap.reset(new TPixel[256]);
    TPixel32 *pix = m_cmap.get();
    for (UINT i = 0; i < cmaplen; ++i) {
      pix->b = getc(m_chan);
      pix->g = getc(m_chan);
      pix->r = getc(m_chan);
      pix->m = 255;
      if (!threeByteEntries) getc(m_chan);
      if (pix->r != pix->g || pix->g != pix->b) greyPalette = false;
      ++pix;
    }
  }
  // The line readers of a palette image deliver the palette's colours as
  // full pixels. A single sample per pixel makes the image reader take the
  // red channel alone as a greymap, which is right for a grey palette and
  // loses every other colour, so a palette with colour reports three.
  const int paletteSamples = greyPalette ? 1 : 3;

  /*
if (hd->biSize != BMP_WIN_OS2_OLD)
{
// Waste any unused bytes between the colour map (if present)
// and the start of the actual bitmap data.
while (hd->biPad > 0)
{
  (void) getc(m_chan);
  hd->biPad--;
}
}
*/
  // get information about the portion of the image to load
  // get_info_region(&info, x1, y1, x2, y2, scale,
  //		  (int)hd->biWidth,   (int)hd->biHeight, TNZ_BOTLEFT);

  //   skip_bmp_lines(fp, hd->biWidth, (unsigned int)(info.startScanRow-1),
  //   (unsigned int)SEEK_CUR, subtype);

  int lx = m_info.m_lx;

  switch (m_header.biBitCount) {
  case 1:
    m_info.m_samplePerPixel = paletteSamples;
    m_readLineMethod        = &BmpReader::read1Line;
    m_lineSize              = (lx + 7) / 8;
    break;
  case 4:
    m_info.m_samplePerPixel = paletteSamples;
    if (m_header.biCompression == BMP_BI_RGB)
      m_readLineMethod = &BmpReader::read4Line;
    else if (m_header.biCompression == BMP_BI_RLE4) {
      m_readLineMethod = &BmpReader::readRleLine;
      m_rleBits        = 4;
    }
    m_lineSize = (lx + 1) / 2;
    break;
  case 8:
    m_info.m_samplePerPixel = paletteSamples;
    if (m_header.biCompression == BMP_BI_RGB)
      m_readLineMethod = &BmpReader::read8Line;
    else if (m_header.biCompression == BMP_BI_RLE8) {
      m_readLineMethod = &BmpReader::readRleLine;
      m_rleBits        = 8;
    }
    m_lineSize = lx;
    break;
  case 16:
    m_info.m_samplePerPixel = 3;
    if (m_header.biCompression == 0)  // BI_RGB
      m_readLineMethod = &BmpReader::read16m555Line;
    else if (m_header.biCompression == BMP_BI_BITFIELDS) {
      if (!masksInHeader)
        for (UINT &mask : bitMasks) mask = getint(m_chan);
      if (bitMasks[1] == 0x7E0)
        m_readLineMethod = &BmpReader::read16m565Line;
      else
        m_readLineMethod = &BmpReader::read16m555Line;
    }
    m_lineSize = lx * 2;
    break;
  case 24:
    m_info.m_samplePerPixel = 3;
    m_readLineMethod        = &BmpReader::read24Line;
    m_lineSize              = lx * 3;
    break;
  case 32:
    m_info.m_samplePerPixel = 3;
    m_readLineMethod        = &BmpReader::read32Line;
    m_lineSize              = lx * 4;
    break;
  }
  // A bit depth and compression no line reader decodes would leave the rows as
  // they were in the caller's buffer.
  if (m_readLineMethod == &BmpReader::readNoLine)
    throw TImageException(
        TFilePath(), "Invalid BMP: no reader for " +
                         std::to_string(m_header.biBitCount) +
                         " bits per pixel with compression " +
                         std::to_string(m_header.biCompression));
  m_lineSize += 3 - ((m_lineSize + 3) & 3);
  fseek(m_chan, m_header.bfOffBits, SEEK_SET);
}

//---------------------------------------------------------

void BmpReader::readLine(char *buffer, int x0, int x1, int shrink) {
  (this->*m_readLineMethod)(buffer, x0, x1, shrink);
}

//---------------------------------------------------------

int BmpReader::readNoLine(char *buffer, int x0, int x1, int shrink) {
  skipBytes(m_lineSize);
  return 0;
}

//---------------------------------------------------------

int BmpReader::read1Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;

  // pix += x0;
  if (x0 > 0) skipBytes(x0 / 8);

  TPixel32 *endPix = pix + x1 + 1;

  int value = 0;
  int index = x0;

  if (x0 % 8 != 0) {
    value = getc(m_chan);
    for (index = x0; index < x0 + 8 - (x0 % 8); index += shrink) {
      pix[index] = m_cmap[(value >> (7 - ((index) % 8))) & 1];
    }
  }
  value         = getc(m_chan);
  int prevBlock = index / 8;
  for (int j = index; pix + j < endPix; j += shrink) {
    if (j / 8 > prevBlock) value = getc(m_chan);
    prevBlock                    = j / 8;
    pix[j]                       = m_cmap[(value >> (7 - (j % 8))) & 1];
  }

  /*
while(pix+8<=endPix)
{
value = getc(m_chan);
pix[0] = m_cmap[(value>>7)&1];
pix[1] = m_cmap[(value>>6)&1];
pix[2] = m_cmap[(value>>5)&1];
pix[3] = m_cmap[(value>>4)&1];
pix[4] = m_cmap[(value>>3)&1];
pix[5] = m_cmap[(value>>2)&1];
pix[6] = m_cmap[(value>>1)&1];
pix[7] = m_cmap[(value>>0)&1];
   pix +=8*shrink;
   if(shrink>1) value = getc(m_chan);
//pix+=8*shrink;
   //if(pix+8<endPix && shrink>1) skipBytes(shrink-1);
}
if(pix<endPix)
{
value = getc(m_chan);
assert(pix+8>=endPix);
for(int j=0; pix+j<endPix; j++)
pix[j] = m_cmap[(value>>(7-j))&1];
}		*/
  if ((m_info.m_lx - x1) / 8 > 0) {
    skipBytes((m_info.m_lx - x1) / 8);
  }

  int bytes = (m_info.m_lx + 7) / 8;
  if (m_lineSize - bytes > 0) skipBytes(m_lineSize - bytes);
  return 0;
}

//---------------------------------------------------------

int BmpReader::read4Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;

  // A byte holds two pixels, the first in its high nibble.
  const int firstByte = x0 / 2;
  const int lastByte  = x1 / 2;
  skipBytes(firstByte);
  for (int byte = firstByte; byte <= lastByte; ++byte) {
    const int value = getc(m_chan);
    if (2 * byte >= x0) pix[2 * byte] = m_cmap[(value >> 4) & 0xF];
    if (2 * byte + 1 <= x1) pix[2 * byte + 1] = m_cmap[value & 0xF];
  }

  // The rest of the row, with its padding to a multiple of four bytes
  skipBytes(m_lineSize - (lastByte + 1));
  return 0;
}

//---------------------------------------------------------

int BmpReader::read8Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;

  if (x0 > 0) skipBytes(x0);
  pix += x0;
  TPixel32 *endPix = pix + x1 - x0 + 1;

  while (pix < endPix) {
    // The end of a truncated file leaves index 0, as run-length codes do
    // for the pixels they leave out.
    const int value = getc(m_chan);
    *pix++          = m_cmap[value == EOF ? 0 : value];
    if (pix < endPix && shrink > 1) {
      skipBytes(shrink - 1);
      pix += (shrink - 1);
    }
  }

  if (m_info.m_lx - x1 - 1 > 0) {
    skipBytes(m_info.m_lx - x1 - 1);
  }

  if (m_lineSize - m_info.m_lx > 0) skipBytes(m_lineSize - m_info.m_lx);
  return 0;
}

//---------------------------------------------------------

int BmpReader::readRleLine(char *buffer, int x0, int x1, int shrink) {
  decodeRleRow();
  TPixel32 *pix  = (TPixel32 *)buffer;
  const int last = std::min(x1, int(m_rleRow.size()) - 1);
  for (int x = x0; x <= last; x += shrink) pix[x] = m_cmap[m_rleRow[x]];
  return 0;
}

//---------------------------------------------------------

// Decodes the next row of a run-length coded bitmap (RLE8, or RLE4 with two
// pixels to a byte) into m_rleRow as palette indices. A row ends at an end of
// line code, an end of bitmap code or a delta that moves down. What the codes
// leave out stays index 0, and nothing is written past the row.
void BmpReader::decodeRleRow() {
  const int lx = m_info.m_lx;
  m_rleRow.assign(size_t(lx), 0);
  if (m_rleBlankRows > 0) {
    --m_rleBlankRows;
    return;
  }
  if (m_rleDone) return;

  int x       = m_rleColumn;
  m_rleColumn = 0;
  auto put    = [&](int index) {
    if (x < lx) m_rleRow[size_t(x++)] = (unsigned char)index;
  };

  for (;;) {
    const int count = getc(m_chan);
    const int value = getc(m_chan);
    if (count < 0 || value < 0) {
      m_rleDone = true;
      return;
    }
    if (count > 0) {  // an encoded run: the byte repeated, or two nibbles
      for (int i = 0; i < count; ++i)
        put(m_rleBits == 8 ? value : (i % 2 == 0 ? value >> 4 : value & 15));
      continue;
    }
    if (value == 0) return;  // end of line
    if (value == 1) {        // end of bitmap
      m_rleDone = true;
      return;
    }
    if (value == 2) {  // delta: right by dx, down by dy
      const int dx = getc(m_chan);
      const int dy = getc(m_chan);
      if (dx < 0 || dy < 0) {
        m_rleDone = true;
        return;
      }
      x = std::min(x + dx, lx);
      if (dy > 0) {
        m_rleBlankRows = dy - 1;
        m_rleColumn    = x;
        return;
      }
      continue;
    }
    // an absolute run of `value` pixels, padded to a 16-bit boundary
    int data = 0;
    for (int i = 0; i < value; ++i) {
      if (m_rleBits == 8 || i % 2 == 0) data = getc(m_chan);
      if (data < 0) {
        m_rleDone = true;
        return;
      }
      put(m_rleBits == 8 ? data : (i % 2 == 0 ? data >> 4 : data & 15));
    }
    const int bytes = m_rleBits == 8 ? value : (value + 1) / 2;
    if (bytes % 2 != 0) getc(m_chan);
  }
}

//---------------------------------------------------------

int BmpReader::read16m555Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;
  if (x0 > 0) skipBytes(2 * x0);
  pix += x0;
  TPixel32 *endPix = pix + x1 - x0 + 1;

  while (pix < endPix) {
    int v  = getshort(m_chan);
    int r  = (v >> 10) & 0x1F;
    int g  = (v >> 5) & 0x1F;
    int b  = v & 0x1F;
    pix->r = r << 3 | r >> 2;
    pix->g = g << 3 | g >> 2;
    pix->b = b << 3 | b >> 2;
    pix->m = 255;
    pix += shrink;
    if (pix < endPix && shrink > 1) skipBytes(2 * (shrink - 1));
  }
  if (m_info.m_lx - x1 - 1 > 0) skipBytes(2 * (m_info.m_lx - x1 - 1));

  if (m_lineSize - 2 * m_info.m_lx > 0) skipBytes(m_lineSize - 2 * m_info.m_lx);
  return 0;
}

//---------------------------------------------------------

int BmpReader::read16m565Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;
  if (x0 > 0) skipBytes(2 * x0);
  pix += x0;
  TPixel32 *endPix = pix + x1 - x0 + 1;

  while (pix < endPix) {
    int v  = getshort(m_chan);
    int r  = (v >> 11) & 0x1F;
    int g  = (v >> 5) & 0x3F;
    int b  = v & 0x1F;
    pix->r = r << 3 | r >> 2;
    pix->g = g << 2 | g >> 4;
    pix->b = b << 3 | b >> 2;
    pix->m = 255;
    pix += shrink;
    if (pix < endPix && shrink > 1) skipBytes(2 * (shrink - 1));
  }
  if (m_info.m_lx - x1 - 1 > 0) skipBytes(2 * (m_info.m_lx - x1 - 1));

  if (m_lineSize - 2 * m_info.m_lx > 0) skipBytes(m_lineSize - 2 * m_info.m_lx);
  return 0;
}
//---------------------------------------------------------

int BmpReader::read24Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;
  if (x0 > 0) skipBytes(3 * x0);
  pix += x0;
  TPixel32 *endPix = pix + x1 - x0 + 1;

  while (pix < endPix) {
    pix->b = getc(m_chan);
    pix->g = getc(m_chan);
    pix->r = getc(m_chan);
    pix->m = 255;
    pix += shrink;
    if (pix < endPix && shrink > 1) skipBytes(3 * (shrink - 1));
  }
  if (m_info.m_lx - x1 - 1 > 0) skipBytes(3 * (m_info.m_lx - x1 - 1));

  if (m_lineSize - 3 * m_info.m_lx > 0) skipBytes(m_lineSize - 3 * m_info.m_lx);
  return 0;
}

//---------------------------------------------------------

int BmpReader::read32Line(char *buffer, int x0, int x1, int shrink) {
  TPixel32 *pix = (TPixel32 *)buffer;
  if (x0 > 0) skipBytes(4 * x0);
  pix += x0;
  TPixel32 *endPix = pix + x1 - x0 + 1;

  while (pix < endPix) {
    pix->b = getc(m_chan);
    pix->g = getc(m_chan);
    pix->r = getc(m_chan);
    pix->m = getc(m_chan);
    pix += shrink;
    if (pix < endPix && shrink > 1) skipBytes(4 * (shrink - 1));
  }
  if (m_info.m_lx - x1 - 1 > 0) skipBytes(4 * (m_info.m_lx - x1 - 1));
  if (m_lineSize - 4 * m_info.m_lx > 0) skipBytes(m_lineSize - 4 * m_info.m_lx);
  return 0;
}

//=========================================================

class BmpWriter final : public Tiio::Writer {
  FILE *m_chan;
  int m_bitPerPixel;
  int m_compression;

public:
  BmpWriter();
  ~BmpWriter();

  void open(FILE *file, const TImageInfo &info) override;

  void flush() override { fflush(m_chan); }

  void writeLine(char *buffer) override;

  // for now opentoonz does not support bmp format with alpha channel
  bool writeAlphaSupported() const override { return false; }
};

//---------------------------------------------------------

BmpWriter::BmpWriter() : m_chan(0) {}

//---------------------------------------------------------

BmpWriter::~BmpWriter() { delete m_properties; }

//---------------------------------------------------------

void BmpWriter::open(FILE *file, const TImageInfo &info) {
  m_chan = file;

  m_info = info;
  int lx = m_info.m_lx;
  int ly = m_info.m_ly;

  if (!m_properties) m_properties = new Tiio::BmpWriterProperties();

  TEnumProperty *p =
      (TEnumProperty *)(m_properties->getProperty("Bits Per Pixel"));
  assert(p);
  std::string str = ::to_string(p->getValue());
  m_bitPerPixel   = atoi(str.c_str());

  int cmapSize                  = 0;
  std::vector<TPixel> *colormap = 0;

  if (m_bitPerPixel == 8) {
    TPointerProperty *colormapProp =
        (TPointerProperty *)(m_properties->getProperty("Colormap"));
    if (colormapProp) {
      colormap = (std::vector<TPixel> *)colormapProp->getValue();
      cmapSize = colormap->size();
    } else
      cmapSize = 256;
  }

  assert(m_bitPerPixel == 8 || m_bitPerPixel == 24);

  int bytePerLine = ((lx * m_bitPerPixel + 31) / 32) * 4;

  int fileSize = 14                  // file header
                 + 40                // info header
                 + cmapSize * 4      // colormap size
                 + bytePerLine * ly  // image size
      ;
  int offset      = 14 + 40 + cmapSize * 4;
  int compression = 0;
  int imageSize   = bytePerLine * ly;

  putc('B', m_chan);
  putc('M', m_chan);  // BMP file magic number

  putint(m_chan, fileSize);
  putshort(m_chan, 0);  // reserved1
  putshort(m_chan, 0);  // reserved2

  putint(m_chan, offset);  // offset from BOfile to BObitmap

  putint(m_chan, 40);               // size of bitmap info header
  putint(m_chan, m_info.m_lx);      // width
  putint(m_chan, m_info.m_ly);      // height
  putshort(m_chan, 1);              // must be '1'
  putshort(m_chan, m_bitPerPixel);  // 1,4,8, or 24
  putint(m_chan, compression);      // BMP_BI_RGB, BMP_BI_RLE8 or BMP_BI_RLE4
  putint(m_chan, imageSize);        // size of raw image data
  putint(m_chan, 0);                // dpi * 39" per meter
  putint(m_chan, 0);                // dpi * 39" per meter
  putint(m_chan, cmapSize);         // colors used in cmap
  putint(m_chan, 0);                // same as above

  if (colormap)
    for (int i = 0; i < (int)colormap->size(); i++) {
      putc((*colormap)[i].b, m_chan);
      putc((*colormap)[i].g, m_chan);
      putc((*colormap)[i].r, m_chan);
      putc(0, m_chan);
    }
  else
    for (int i = 0; i < cmapSize; i++)  // palette!!
    {
      putc(i, m_chan);
      putc(i, m_chan);
      putc(i, m_chan);
      putc(0, m_chan);
    }
}

//---------------------------------------------------------

void BmpWriter::writeLine(char *buffer) {
  int lx = m_info.m_lx;

  int j;

  switch (m_bitPerPixel) {
  case 24: {
    TPixel32 *pix = (TPixel32 *)buffer;
    for (j = 0; j < lx; j++) {
      putc(pix->b, m_chan);
      putc(pix->g, m_chan);
      putc(pix->r, m_chan);
      ++pix;
    }
    int bytes = lx * 3;
    while (bytes & 3) {
      putc(0, m_chan);
      bytes++;
    }
    break;
  }
  case 8: {
    TPixelGR8 *pix = (TPixelGR8 *)buffer;
    for (j = 0; j < lx; j++) {
      putc(pix->value, m_chan);
      ++pix;
    }
    while (lx & 3) {
      putc(0, m_chan);
      lx++;
    }
    break;
  }
  default:
    assert(false);
  }
  ftell(m_chan);
}

//=========================================================

Tiio::Reader *Tiio::makeBmpReader() { return new BmpReader(); }

//=========================================================

Tiio::Writer *Tiio::makeBmpWriter() { return new BmpWriter(); }

//=========================================================

Tiio::BmpWriterProperties::BmpWriterProperties()
    : m_pixelSize("Bits Per Pixel") {
  m_pixelSize.addValue(L"24 bits");
  m_pixelSize.addValue(L"8 bits (Greyscale)");
  bind(m_pixelSize);
}

void Tiio::BmpWriterProperties::updateTranslation() {
  m_pixelSize.setQStringName(tr("Bits Per Pixel"));
  m_pixelSize.setItemUIName(L"24 bits", tr("24 bits"));
  m_pixelSize.setItemUIName(L"8 bits (Greyscale)", tr("8 bits (Greyscale)"));
}
