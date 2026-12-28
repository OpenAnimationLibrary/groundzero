

#include "ttoonzimage.h"
#include "tpalette.h"
#include <algorithm>
#include <utility>
#include <mutex>
//#include "ttile.h"
//#include "transparencyCheck.h"

//---------------------------------------------------------

TToonzImage::TToonzImage()
    : m_ras()
    , m_dpix(0)
    , m_dpiy(0)
    , m_subsampling(1)
    , m_name("")
    , m_savebox()
    //, m_hPos(0.0)
    , m_offset(0, 0)
    , m_size() {}

//---------------------------------------------------------

TToonzImage::TToonzImage(const TRasterCM32P &ras, const TRect &saveBox)
    : m_ras(ras)
    , m_size(ras->getSize())
    , m_dpix(0)
    , m_dpiy(0)
    , m_subsampling(1)
    , m_name("")
    , m_savebox(saveBox)
    //, m_hPos(0.0)
    , m_offset(0, 0) {
  assert(ras->getBounds().contains(saveBox));
}

//---------------------------------------------------------

TToonzImage::TToonzImage(const TToonzImage &src)
    : m_ras(TRasterCM32P())
    , m_dpix(src.m_dpix)
    , m_dpiy(src.m_dpiy)
    , m_subsampling(src.m_subsampling)
    , m_name(src.m_name)
    , m_savebox(src.m_savebox)
    //, m_hPos(src.m_hPos)
    , m_offset(src.m_offset)
    , m_size(src.m_size)
    , m_inkMask(src.m_inkMask) {
  if (src.m_ras)  // src non e' compressa
  {
    m_ras = src.m_ras->clone();
  } else {
    assert(false);
    assert(!src.m_ras);
  }

  TPalette *palette = src.getPalette();
  if (palette) {
    m_palette = palette->clone();
    m_palette->addRef();
  } else
    m_palette = 0;
}

//---------------------------------------------------------

TToonzImageP TToonzImage::clone() const { return TToonzImageP(cloneImage()); }

//---------------------------------------------------------

TToonzImage::~TToonzImage() {}

//---------------------------------------------------------

TImage *TToonzImage::cloneImage() const { return new TToonzImage(*this); }

//=========================================================

void TToonzImage::setSubsampling(int s) { m_subsampling = s; }

//---------------------------------------------------------

void TToonzImage::setSavebox(const TRect &rect) {
  QMutexLocker sl(&m_mutex);

  // assert(m_lockCount>0);
  assert(m_ras);
  m_savebox = TRect(m_size) * rect;
  if (hasInkMask()) {
    std::lock_guard<TRaster> lock(*m_ras.getPointer());
    for (const auto &sample : m_inkMask) {
      const auto &pixel = m_ras->pixels(sample.y)[sample.x];
      if (pixel.isPurePaint() && pixel.getInk() == sample.ink)
        m_savebox += TRect(sample.x, sample.y, sample.x, sample.y);
    }
  }
  assert(TRect(m_size).contains(m_savebox));
}

//---------------------------------------------------------

namespace {

//---------------------------------------------------------
// il clipRect fa riferimento alle coordinate di rasIn
// se clipRect.isEmpty() allora aggiorna tutto

/*
void doUpdateRas32(const TRaster32P   &rasOut,
                   const TRasterCM32P &rasIn,
                   TPaletteP palette,
                   const TRect &theClipRect,
                                                                         bool
transparencyCheck,
                                                                         bool
applyFx)
{
  assert(palette);
  assert(rasIn && rasOut);

  applyFx = true;

  TRect clipRect(theClipRect);
  if(clipRect.isEmpty())
    clipRect = rasIn->getBounds();
  else
    {
     if(!clipRect.overlaps(rasIn->getBounds())) return;
     clipRect = clipRect * rasIn->getBounds();
    }
  if (clipRect.isEmpty())
    return;

        TRect clipRectIn, clipRectOut;

        if (applyFx && palette->getFxRects(clipRect, clipRectIn, clipRectOut))
          {
                TRect rAux = clipRectIn;
                TRasterP rAuxIn = rasIn->extract(clipRectIn);
                if (rAux!=clipRectIn && rAux!=rasIn->getBounds())
                  {
                        TRasterCM32P rNew(rAux.getSize());
                        TRect tmpRect = clipRectIn - rAux.getP00();
      rNew->extract(tmpRect)->copy(rAuxIn);
      rAuxIn = rNew;
                        clipRectIn = rAux;
                        }
    TTile tileIn(rAuxIn, convert(clipRectIn.getP00()));

                rAux = clipRectOut;
    TRasterP rAuxOut = rasOut->extract(clipRectOut);
    TTile tileOut(rAuxOut, convert(clipRectOut.getP00()));
    TRop::convert(tileOut, tileIn, palette, transparencyCheck, true);
    }
        else
          {
                TRect clipRectIn = clipRect;
                TRect clipRectOut = clipRect;
                TRasterP _rasOut = rasOut->extract(clipRectOut);
                TRasterP _rasIn;

                _rasIn = rasIn->extract(clipRectIn);

    TRop::convert(TTile(_rasOut, convert(clipRectOut.getP00())),
                              TTile(_rasIn,  convert(clipRectIn.getP00())),
                                                                        palette,
transparencyCheck, false);
                }
}

*/

}  // anonymous namespace

//---------------------------------------------------------
/*
TRaster32P TToonzImage::getRGBM(bool readOnly, bool computeFx)
{

  if (readOnly)
  {
    QMutexLocker sl(m_mutex);

    if (m_ras32)
      return m_ras32->clone();

    TRasterCM32P rasCM32;
    if (m_ras)
      rasCM32 = m_ras;
    else
      rasCM32 = getCMapped(true);

    assert(rasCM32);

    TPalette *palette = getPalette();
    assert(palette);

    TRaster32P ras32(rasCM32->getSize());
    const TPixel32 bgColor(255,255,255,0);
    ras32->fillOutside(m_savebox, bgColor);

    doUpdateRas32(ras32, rasCM32, palette, m_savebox, false, computeFx);
    return ras32;
  }
  else
  {
    QMutexLocker sl(m_mutex);
    return m_ras32;
  }
}
*/
//---------------------------------------------------------

TRasterCM32P TToonzImage::getCMapped(/*bool readOnly*/) const {
  /*
if (readOnly)
{
{
QMutexLocker sl(m_mutex);
if (m_ras)
  return m_ras->clone();
}

return decompress();
}
else
*/
  {
    // QMutexLocker sl(&m_mutex);
    return m_ras;
  }
}

//---------------------------------------------------------

void TToonzImage::setCMapped(const TRasterCM32P &ras) {
  QMutexLocker sl(&m_mutex);
  if (m_ras.getPointer() != ras.getPointer()) m_inkMask.clear();
  m_ras     = ras;
  m_size    = ras->getSize();
  m_savebox = ras->getBounds();
  // delete [] m_compressedBuffer;
  // m_compressedBuffer = 0;
  // m_compressedBufferSize = 0;
}

//---------------------------------------------------------

void TToonzImage::getCMapped(const TRasterCM32P &ras) {
  assert(ras && ras->getSize() == m_size);

  QMutexLocker sl(&m_mutex);
  if (m_ras) ras->copy(m_ras);
  /*
else
decompress(ras);
*/
}

namespace {

bool activeMask(const TToonzImage::MaskedInk &sample, const TPixelCM32 &pixel) {
  return pixel.isPurePaint() && pixel.getInk() == sample.ink;
}

}  // namespace

TToonzImage::InkMask TToonzImage::inkMask() const {
  InkMask live;
  if (!hasInkMask()) return live;
  live.reserve(m_inkMask.size());
  std::lock_guard<TRaster> guard(*m_ras.getPointer());
  for (const auto &sample : m_inkMask)
    if (activeMask(sample, m_ras->pixels(sample.y)[sample.x]))
      live.push_back(sample);
  return live;
}

void TToonzImage::setInkMask(InkMask mask) {
  if (!m_ras) return;
  if (!std::is_sorted(mask.begin(), mask.end()))
    std::sort(mask.begin(), mask.end());
  std::lock_guard<TRaster> guard(*m_ras.getPointer());
  // Never undo intervening paint edits when revealing a masked line.
  for (const auto &sample : m_inkMask) {
    auto &pixel = m_ras->pixels(sample.y)[sample.x];
    if (activeMask(sample, pixel)) pixel.setTone(sample.tone);
  }
  auto out = mask.begin();
  for (const auto &sample : mask) {
    if (!m_ras->getBounds().contains(TPoint(sample.x, sample.y)) ||
        sample.ink > TPixelCM32::getMaxInk() || sample.tone == 255 ||
        (out != mask.begin() && !(*(out - 1) < sample)))
      continue;
    auto &pixel = m_ras->pixels(sample.y)[sample.x];
    if (pixel.getInk() != sample.ink ||
        (!pixel.isPurePaint() && pixel.getTone() != sample.tone))
      continue;
    pixel.setTone(255);
    m_savebox += TRect(sample.x, sample.y, sample.x, sample.y);
    *out++ = sample;
  }
  mask.erase(out, mask.end());
  m_inkMask = std::move(mask);
}

TRasterCM32P TToonzImage::inkRaster(bool forFill) const {
  if (!hasInkMask()) return m_ras;
  TRasterCM32P work = m_ras->clone();
  std::lock_guard<TRaster> guard(*work.getPointer());
  for (const auto &sample : m_inkMask) {
    auto &pixel = work->pixels(sample.y)[sample.x];
    if (!activeMask(sample, pixel)) continue;
    if (!forFill || sample.invisible)
      pixel.setTone(sample.tone);
    else
      pixel.setInk(0);
  }
  return work;
}

void TToonzImage::commitFillRaster(const TRasterCM32P &work,
                                   const TPoint &origin) {
  if (!hasInkMask() || !work || work.getPointer() == m_ras.getPointer()) return;
  // The tile saver watches the flattened destination while Fill runs on a
  // private copy. Restore its mask markers before publishing changed paint.
  {
    std::lock_guard<TRaster> src(*m_ras.getPointer());
    std::lock_guard<TRaster> dst(*work.getPointer());
    for (const auto &sample : m_inkMask) {
      const TPoint p = TPoint(sample.x, sample.y) - origin;
      if (!work->getBounds().contains(p)) continue;
      const auto &old = m_ras->pixels(sample.y)[sample.x];
      if (!activeMask(sample, old)) continue;
      auto &pixel = work->pixels(p.y)[p.x];
      pixel       = TPixelCM32(old.getInk(), pixel.getPaint(), 255);
    }
  }
  m_ras->copy(work, origin);
}
