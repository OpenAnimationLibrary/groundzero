

// TnzCore includes
#include "tfilepath.h"
#include "tfiletype.h"
#include "tstream.h"
#include "tsystem.h"
#include "timagecache.h"
#include "tpixelutils.h"
#include "tropcm.h"
#include "timageinfo.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "tofflinegl.h"
#include "tgl.h"
#include "tvectorrenderdata.h"
#include "tstroke.h"
#include "tthreadmessage.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tvectorimage.h"
#include "ttoonzimage.h"
#include "tmeshimage.h"

// TnzExt includes
#include "ext/meshutils.h"

// TnzLib includes
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/txsheet.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshlevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshchildlevel.h"
#include "toonz/tstageobjectspline.h"
#include "toonz/preferences.h"
#include "toonz/sceneresources.h"
#include "toonz/stage2.h"
#include "toonz/stage.h"
#include "toonz/stagevisitor.h"
#include "toonz/stageplayer.h"
#include "toonz/imagemanager.h"
#include "trop.h"

// TnzQt includes
#include "toonzqt/browserbackup.h"
#include "toonzqt/gutil.h"

#include "toonzqt/icongenerator.h"

#include <QCoreApplication>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <utility>
#include <vector>

//=============================================================================

//===================================
//
//    Local namespace
//
//-----------------------------------

namespace {
const TDimension IconSize(80, 60);
TDimension FilmstripIconSize(0, 0);

// Access name-based storage
std::set<std::string> iconsMap;
typedef std::set<std::string>::iterator IconIterator;
std::map<std::string, std::deque<std::string>> responsiveIconKeys;
const int kMaxResponsiveIconSizes = 3;
#ifdef BUILD_UI_PORT_TESTS
IconGenerator::TaskTestHook taskTestHook;
#endif

//-----------------------------------------------------------------------------

// Returns true if the image request was already submitted.
bool getIcon(const std::string &iconName, QPixmap &pix,
             TXshSimpleLevel *simpleLevel = 0,
             TDimension standardSize      = TDimension(0, 0)) {
  IconIterator it;
  it = iconsMap.find(iconName);

  if (it != iconsMap.end()) {
    TImageP im         = TImageCache::instance()->get(iconName, false);
    TToonzImage *timgp = dynamic_cast<TToonzImage *>(im.getPointer());

    if (simpleLevel && timgp) {
      IconGenerator::Settings settings =
          IconGenerator::instance()->getSettings();

      TRaster32P icon(timgp->getSize());
      icon->clear();
      icon->fill((settings.m_blackBgCheck) ? TPixel::Black : TPixel::White);
      if (settings.m_transparencyCheck || settings.m_inkIndex != -1 ||
          settings.m_paintIndex != -1) {
        TRop::CmappedQuickputSettings s;
        s.m_globalColorScale  = TPixel32::Black;
        s.m_inksOnly          = false;
        s.m_transparencyCheck = settings.m_transparencyCheck;
        s.m_blackBgCheck      = settings.m_blackBgCheck;
        s.m_inkIndex          = settings.m_inkIndex;
        s.m_paintIndex        = settings.m_paintIndex;
        Preferences::instance()->getTranspCheckData(
            s.m_transpCheckBg, s.m_transpCheckInk, s.m_transpCheckPaint);
        s.m_inkCheckEnabled   = settings.m_inkCheckEnabled;
        s.m_ink1CheckEnabled  = settings.m_ink1CheckEnabled;
        s.m_paintCheckEnabled = settings.m_paintCheckEnabled;
        s.m_inkCheckColor     = Preferences::instance()->getInkCheckColor();
        s.m_ink1CheckColor    = Preferences::instance()->getInk1CheckColor();
        s.m_paintCheckColor   = Preferences::instance()->getPaintCheckColor();

        TRop::quickPut(icon, timgp->getRaster(), simpleLevel->getPalette(),
                       TAffine(), s);
      } else
        TRop::quickPut(icon, timgp->getRaster(), simpleLevel->getPalette(),
                       TAffine());
      pix = rasterToQPixmap(icon, false);
      return true;
    }
    TRasterImageP img = static_cast<TRasterImageP>(im);

    if (!img) {
      pix = QPixmap();
      return true;
    }
    assert(!(TRasterGR8P)img->getRaster());
    const TRaster32P ras = img->getRaster();
    if (!ras || ras->getLx() <= 0 || ras->getLy() <= 0) {
      TImageCache::instance()->remove(iconName);
      iconsMap.erase(iconName);
      pix = QPixmap();
      return false;
    }
    bool isHighDpi = false;
    // If the icon raster obtained in higher resolution than the standard
    // icon size, it may be icon displayed in high dpi monitors.
    // In such case set the device pixel ratio to the pixmap.
    // Note that the humbnails of regular levels are standardsize even if
    // they are displayed in high dpi monitors for now.
    if (standardSize != TDimension(0, 0) &&
        ras->getSize().lx > standardSize.lx &&
        ras->getSize().ly > standardSize.ly)
      isHighDpi = true;
    pix = rasterToQPixmap(ras, false, isHighDpi);
    return true;
  }

  return false;
}

//-----------------------------------------------------------------------------

void setIcon(const std::string &iconName, const TRaster32P &icon) {
  if (iconsMap.find(iconName) != iconsMap.end())
    TImageCache::instance()->add(iconName, TRasterImageP(icon), true);
}

//-----------------------------------------------------------------------------
/*! Cache icon data in TToonzImage format if ToonzImageIconRenderer generates
 * them
 */
void setIcon_TnzImg(const std::string &iconName, const TRasterCM32P &icon) {
  if (iconsMap.find(iconName) != iconsMap.end())
    TImageCache::instance()->add(
        iconName, TToonzImageP(icon, TRect(icon->getSize())), true);
}

//-----------------------------------------------------------------------------

void removeIcon(const std::string &iconName) {
  IconIterator it;
  it = iconsMap.find(iconName);
  if (it != iconsMap.end()) {
    TImageCache::instance()->remove(iconName);
  }
  iconsMap.erase(iconName);
}

//-----------------------------------------------------------------------------

std::string responsiveIconKey(const std::string &baseId, const TDimension &size,
                              int renumberCount) {
  return baseId + "_r_" + std::to_string(size.lx) + "x" +
         std::to_string(size.ly) + "_" + std::to_string(renumberCount);
}

std::string filmstripIconBaseId(TXshSimpleLevel *sl, const TFrameId &fid) {
  const int status = sl->getFrameStatus(fid);
  if (sl->getType() == TZP_XSHLEVEL &&
      status & TXshSimpleLevel::CleanupPreview) {
    sl->setFrameStatus(fid, status & ~TXshSimpleLevel::CleanupPreview);
    std::string id = sl->getIconId(fid);
    sl->setFrameStatus(fid, status);
    return id;
  }
  return sl->getIconId(fid);
}

void removeResponsiveSizedIcons(const std::string &baseId) {
  auto it = responsiveIconKeys.find(baseId);
  if (it == responsiveIconKeys.end()) return;
  for (const std::string &key : it->second) removeIcon(key);
  responsiveIconKeys.erase(it);
}

void retainResponsiveIcon(const std::string &baseId, const std::string &key) {
  std::deque<std::string> &keys = responsiveIconKeys[baseId];
  auto found                    = std::find(keys.begin(), keys.end(), key);
  if (found != keys.end()) keys.erase(found);
  keys.push_back(key);
  while ((int)keys.size() > kMaxResponsiveIconSizes) {
    removeIcon(keys.front());
    keys.pop_front();
  }
}

//-----------------------------------------------------------------------------

bool isUnpremultiplied(const TRaster32P &r) {
  int lx = r->getLx();
  int y  = r->getLy();
  r->lock();
  while (--y >= 0) {
    TPixel32 *pix    = r->pixels(y);
    TPixel32 *endPix = pix + lx;
    while (pix < endPix) {
      if (pix->r > pix->m || pix->g > pix->m || pix->b > pix->m) {
        r->unlock();
        return true;
      }
      ++pix;
    }
  }
  r->unlock();
  return false;
}

//-----------------------------------------------------------------------------

void makeChessBackground(const TRaster32P &ras) {
  ras->lock();

  const TPixel32 gray1(230, 230, 230, 255), gray2(180, 180, 180, 255);

  int lx = ras->getLx(), ly = ras->getLy();
  for (int y = 0; y != ly; ++y) {
    TPixel32 *pix = ras->pixels(y), *lineEnd = pix + lx;

    int yCol = (y & 4);

    for (int x = 0; pix != lineEnd; ++x, ++pix)
      if (pix->m != 255) *pix = overPix((x & 4) == yCol ? gray1 : gray2, *pix);
  }

  ras->unlock();
}

}  // namespace

//=============================================================================

//==========================================
//
//    Image-to-Icon conversion methods
//
//------------------------------------------

namespace {

// clear() has made the per-thread context current. Its backing surface may
// still be larger than this request after rendering a larger thumbnail.
void prepareIconGL(const TDimension &iconSize) {
  glViewport(0, 0, iconSize.lx, iconSize.ly);
  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  gluOrtho2D(0, iconSize.lx, 0, iconSize.ly);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();
}

TRaster32P convertToIcon(TVectorImageP vimage, int frame,
                         const TDimension &iconSize,
                         const IconGenerator::Settings &settings) {
  if (!vimage) return TRaster32P();

  TPalette *plt = vimage->getPalette()->clone();
  if (!plt) return TRaster32P();
  plt->setFrame(frame);

  // Image bounding box with a small margin to prevent issues with empty images
  TRectD imageBox;
  {
    QMutexLocker sl(vimage->getMutex());
    imageBox = vimage->getBBox().enlarge(.1);
  }

  TPointD imageCenter = (imageBox.getP00() + imageBox.getP11()) * 0.5;

  // Large vector icons are drawn finer, then reduced, so strokes stay smooth.
  const int ss = (iconSize.lx > 80 || iconSize.ly > 60) && iconSize.lx <= 512 &&
                         iconSize.ly <= 512
                     ? 2
                     : 1;
  const TDimension glSize(iconSize.lx * ss, iconSize.ly * ss);
  TOfflineGL *glContext =
      IconGenerator::instance()->getOfflineGLContext(glSize);

  const int margin = 10 * ss;
  double scx       = (glSize.lx - margin) / imageBox.getLx();
  double scy       = (glSize.ly - margin) / imageBox.getLy();
  double sc        = std::min(scx, scy);
  //  The center point of the image is at the point middle of the pixmap.
  TPointD iconCenter(glSize.lx * 0.5, glSize.ly * 0.5);
  TAffine aff = TScale(sc).place(imageCenter, iconCenter);

  // Initialize VectorRenderData
  TVectorRenderData rd(aff, TRect(glSize), plt, 0, true);

  rd.m_tcheckEnabled  = settings.m_transparencyCheck;
  rd.m_blackBgEnabled = settings.m_blackBgCheck;
  rd.m_drawRegions     = !settings.m_inksOnly;
  rd.m_isIcon          = true;
  rd.m_regionAntialias = (ss > 1);

  // Sync Check Flags
  rd.m_inkCheckEnabled   = settings.m_inkCheckEnabled;
  rd.m_ink1CheckEnabled  = settings.m_ink1CheckEnabled;
  rd.m_paintCheckEnabled = settings.m_paintCheckEnabled;
  rd.m_paintIndex        = settings.m_paintIndex;

  // Define the target color index for highlighting (Priority: Ink > Paint)
  if (rd.m_inkCheckEnabled || rd.m_ink1CheckEnabled)
    rd.m_colorCheckIndex = settings.m_inkIndex;
  else if (rd.m_paintCheckEnabled)
    rd.m_colorCheckIndex = settings.m_paintIndex;
  else
    rd.m_colorCheckIndex = -1;

  // Set check colors from Preferences
  Preferences *pref    = Preferences::instance();
  rd.m_inkCheckColor   = pref->getInkCheckColor();
  rd.m_ink1CheckColor  = pref->getInk1CheckColor();
  rd.m_paintCheckColor = pref->getPaintCheckColor();

  // Draw the vector image to the offline GL context
  glContext->makeCurrent();
  glContext->clear(rd.m_blackBgEnabled ? TPixel::Black : TPixel32::White);
  prepareIconGL(glSize);
  glContext->draw(vimage, rd);

  // Retrieve the rendered raster
  TRaster32P ras(glSize);
  glContext->getRaster(ras);
  glContext->doneCurrent();

  delete plt;
  if (ss == 1) return ras;

  TRaster32P icon(iconSize);
  icon->fill(rd.m_blackBgEnabled ? TPixel::Black : TPixel32::White);
  TAffine down = TScale(1.0 / ss).place(ras->getCenterD(), icon->getCenterD());
  TRop::resample(icon, ras, down, TRop::Triangle);
  return icon;
}

//-------------------------------------------------------------------------

TRaster32P convertToIcon(TRasterImageP rimage, const TDimension &iconSize) {
  if (!rimage) return TRaster32P();
  TRasterP ras = rimage->getRaster();
  if (!(TRaster32P)ras && !(TRasterGR8P)ras) return TRaster32P();
  if (ras->getSize() == iconSize) return ras;

  TRaster32P icon(iconSize);
  icon->fill(TPixel32(235, 235, 235));

  double sx = (double)icon->getLx() / ras->getLx();
  double sy = (double)icon->getLy() / ras->getLy();
  double sc = sx < sy ? sx : sy;

  TAffine aff = TScale(sc).place(ras->getCenterD(), icon->getCenterD());
  TRop::resample(icon, ras, aff, TRop::Bilinear);
  TRop::addBackground(icon, TPixel32::White);

  return icon;
}

//-------------------------------------------------------------------------

TRaster32P convertToIcon(TMeshImageP mi, int frame, const TDimension &iconSize,
                         const IconGenerator::Settings &settings) {
  if (!mi) return TRaster32P();

  TOfflineGL *glContext =
      IconGenerator::instance()->getOfflineGLContext(iconSize);
  TRectD imageBox = mi->getBBox().enlarge(.1);
  TPointD imageCenter(0.5 * (imageBox.getP00() + imageBox.getP11()));

  const int margin = 10;
  double scx       = (iconSize.lx - margin) / imageBox.getLx();
  double scy       = (iconSize.ly - margin) / imageBox.getLy();
  double sc        = std::min(scx, scy);

  TPointD iconCenter(iconSize.lx * 0.5, iconSize.ly * 0.5);
  TAffine aff = TScale(sc).place(imageCenter, iconCenter);

  glContext->makeCurrent();
  glContext->clear(settings.m_blackBgCheck ? TPixel::Black : TPixel32::White);
  prepareIconGL(iconSize);

  glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glEnable(GL_LINE_SMOOTH);
  glPushMatrix();
  tglMultMatrix(aff);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glColor4f(0.0f, 1.0f, 0.0f, 0.7f);
  tglDrawEdges(*mi);
  glPopMatrix();
  glPopAttrib();

  TRaster32P ras(iconSize);
  glContext->getRaster(ras);
  glContext->doneCurrent();

  return ras;
}

//-------------------------------------------------------------------------

// What the icon of a scene frame reads of the drawings the editor changes: a
// scene is rendered by the icon worker as a whole, and its vector and mesh
// drawings, which are changed in place, are copied on the GUI thread, as the
// editor holds them when the icon is requested. The worker reads these copies,
// and builds from their files the drawings that are not in the cache.
class DrawingRecorder final : public Stage::Visitor {
public:
  std::vector<std::pair<TXshSimpleLevel *, TFrameId>> m_drawings;

  explicit DrawingRecorder(const ImagePainter::VisualSettings &settings)
      : Stage::Visitor(settings) {}

  void onImage(const Stage::Player &player) override {
    if (player.m_sl) m_drawings.emplace_back(player.m_sl, player.m_fid);
  }
  void onRasterImage(TRasterImage *, const Stage::Player &) override {}
  void enableMask() override {}
  void disableMask() override {}
  void beginMask() override {}
  void endMask() override {}
};

std::map<std::string, TImageP> copyFrameDrawings(ToonzScene *scene,
                                                 TXsheet *xsheet, int row) {
  std::map<std::string, TImageP> copies;
  if (!scene || !xsheet) return copies;

  ImagePainter::VisualSettings settings;
  settings.m_forSceneIcon = true;
  DrawingRecorder recorder(settings);
  Stage::visit(recorder, scene, xsheet, row);

  for (const auto &drawing : recorder.m_drawings) {
    TXshSimpleLevel *level = drawing.first;
    const std::string id   = level->getImageId(drawing.second);
    if (copies.count(id) || !TImageCache::instance()->isCached(id)) continue;

    TImageP image = level->getFrameIcon(drawing.second);
    if (TVectorImageP vector = image)
      copies[id] = TImageP(vector->cloneWithoutRegions().getPointer());
    else if (TMeshImageP mesh = image)
      copies[id] = TImageP(new TMeshImage(*mesh));
  }
  return copies;
}

// The copies of vector drawings have their fill data and not their regions:
// the worker finds them.
void findRegionsOfCopies(const std::map<std::string, TImageP> &copies) {
  for (const auto &copy : copies)
    if (TVectorImageP vector = copy.second) vector->findRegions();
}

}  // namespace

//=============================================================================

//============================
//
//    IconRenderer class
//
//----------------------------

class IconRenderer : public TThread::Runnable {
  TRaster32P m_icon;
  TDimension m_iconSize;
  std::string m_id;

  bool m_started;
  quint64 m_request = 0;
  bool m_completed = false;
  std::shared_ptr<void> m_sceneLease;
#ifdef BUILD_UI_PORT_TESTS
  IconGenerator::TaskTestHook m_testHook;
#endif

public:
  IconRenderer(const std::string &id, const TDimension &iconSize);
  virtual ~IconRenderer();

  void run() final {
#ifdef BUILD_UI_PORT_TESTS
    if (m_testHook) m_testHook(m_request);
#endif
    runIcon();
  }
  virtual void runIcon() = 0;
  virtual ToonzScene *sourceScene() const { return nullptr; }
  void retainSourceScene() {
    m_sceneLease = TSceneHandle::retainScene(sourceScene());
  }
#ifdef BUILD_UI_PORT_TESTS
  void setTestHook(const IconGenerator::TaskTestHook &hook) { m_testHook = hook; }
#endif

  void setIcon(const TRaster32P &icon) { m_icon = icon; }
  TRaster32P getIcon() const { return m_icon; }

  TDimension getIconSize() { return m_iconSize; }
  const std::string &getId() const { return m_id; }

  bool &hasStarted() { return m_started; }
  quint64 &requestId() { return m_request; }
  bool &completed() { return m_completed; }
};

//-----------------------------------------------------------------------------

IconRenderer::IconRenderer(const std::string &id, const TDimension &iconSize)
    : m_icon()
    , m_iconSize(iconSize)
    , m_id(id)
    , m_started(false) {
  connect(this, &IconRenderer::started, IconGenerator::instance(),
          &IconGenerator::onStarted);
  connect(this, &IconRenderer::finished, IconGenerator::instance(),
          &IconGenerator::onFinished);
  connect(this, &IconRenderer::exception, IconGenerator::instance(),
          &IconGenerator::onException);
  connect(this, &IconRenderer::canceled, IconGenerator::instance(),
          &IconGenerator::onCanceled, Qt::QueuedConnection);
  connect(this, &IconRenderer::terminated, IconGenerator::instance(),
          &IconGenerator::onTerminated, Qt::QueuedConnection);
}

//-----------------------------------------------------------------------------

IconRenderer::~IconRenderer() {}

//=============================================================================

//===================================
//
//    Specific icon renderers
//
//-----------------------------------

//=============================================================================

//======================================
//    NoImageIconRenderer class
//--------------------------------------

class NoImageIconRenderer final : public IconRenderer {
public:
  NoImageIconRenderer(const std::string &id, const TDimension &iconSize)
      : IconRenderer(id, iconSize) {}
  void runIcon() override {
    try {
      TRaster32P ras(getIconSize());
      ras->fill(TPixel32::Gray);
      setIcon(ras);
    } catch (...) {
    }
  }
};

//=============================================================================

//======================================
//    VectorImageIconRenderer class
//--------------------------------------

// The icon worker never draws an image the editor can change: the person edits
// the drawing on the GUI thread while the icon renders, and the drawing's
// strokes are neither locked nor immutable. A drawing in the image cache is the
// editor's, so the renderer takes its own copy of it when it is built, on the
// GUI thread. A drawing that is not in the cache is built from its file by the
// worker, apart from the cache, so that it too is the renderer's alone.
class VectorImageIconRenderer final : public IconRenderer {
  TVectorImageP m_vimage;  // The drawing it draws, if it has a copy of it yet
  TXshSimpleLevelP m_sl;
  TFrameId m_fid;
  int m_frame = 0;
  IconGenerator::Settings m_settings;

public:
  // The copy of the drawing of a frame that is in the image cache, or none
  static TVectorImageP copyCachedDrawing(TXshSimpleLevel *sl,
                                         const TFrameId &fid);

  // \p copy is the drawing of the frame as copyCachedDrawing returns it, which
  // renderers of the same frame may share: the worker runs one at a time.
  // The frame's index is taken here, on the thread that asks for the icon: the
  // level's frame table is not safe to read from the worker while it is edited.
  VectorImageIconRenderer(const std::string& id, const TDimension& iconSize,
                          TXshSimpleLevelP sl, const TFrameId& fid,
                          const IconGenerator::Settings& settings,
                          TVectorImageP copy)
      : IconRenderer(id, iconSize)
      , m_vimage(copy)
      , m_sl(sl)
      , m_fid(fid)
      , m_frame(sl->guessIndex(fid))
      , m_settings(settings) {}

  VectorImageIconRenderer(const std::string &id, const TDimension &iconSize,
                          TXshSimpleLevelP sl, const TFrameId &fid,
                          const IconGenerator::Settings &settings)
      : VectorImageIconRenderer(id, iconSize, sl, fid, settings,
                                copyCachedDrawing(sl.getPointer(), fid)) {}

  VectorImageIconRenderer(const std::string &id, const TDimension &iconSize,
                          TVectorImageP vimage,
                          const IconGenerator::Settings &settings)
      : IconRenderer(id, iconSize)
      , m_vimage(vimage)
      , m_sl(0)
      , m_fid(-1)
      , m_settings(settings) {}

  TRaster32P generateRaster(const TDimension &iconSize) const;
  void runIcon() override;
};

//-----------------------------------------------------------------------------

// The copy has the drawing's fill data but not its regions: finding them is
// most of the cost of a full clone, so the worker finds them on the copy.
TVectorImageP VectorImageIconRenderer::copyCachedDrawing(
    TXshSimpleLevel *sl, const TFrameId &fid) {
  if (!sl->isFid(fid)) return TVectorImageP();
  if (!TImageCache::instance()->isCached(sl->getImageId(fid)))
    return TVectorImageP();
  TVectorImageP drawing = sl->getFrameIcon(fid);
  if (!drawing) return TVectorImageP();
  return drawing->cloneWithoutRegions();
}

//-----------------------------------------------------------------------------

TRaster32P VectorImageIconRenderer::generateRaster(
    const TDimension &iconSize) const {
  TVectorImageP vimage = m_vimage;

  int frame = m_frame;
  if (!vimage) {
    assert(m_sl);
    TImageP image = m_sl->getFrameIcon(m_fid, true);
    if (!image) return TRaster32P();
    vimage = (TVectorImageP)image;
    if (!vimage) return TRaster32P();
  }
  assert(vimage);

  TRaster32P ras(convertToIcon(vimage, frame, iconSize, m_settings));

  return ras;
}

//-----------------------------------------------------------------------------

void VectorImageIconRenderer::runIcon() {
  try {
    if (m_vimage) m_vimage->findRegions();
    TRaster32P ras(generateRaster(getIconSize()));

    if (ras) setIcon(ras);
  } catch (...) {
  }
  // The copy of a large drawing is not kept until the request is retired.
  m_vimage = TVectorImageP();
}

//=============================================================================

//======================================
//    SplineImageIconRenderer class
//--------------------------------------

class SplineIconRenderer final : public IconRenderer {
  TStageObjectSpline *m_spline;

public:
  SplineIconRenderer(const std::string &id, const TDimension &iconSize,
                     TStageObjectSpline *spline)
      : IconRenderer(id, iconSize), m_spline(spline) {}

  TRaster32P generateRaster(const TDimension &iconSize) const;
  void runIcon() override;
};

//-----------------------------------------------------------------------------

TRaster32P SplineIconRenderer::generateRaster(
    const TDimension &iconSize) const {
  // get the glContext
  TOfflineGL *glContext =
      IconGenerator::instance()->getOfflineGLContext(iconSize);
  glContext->makeCurrent();
  glContext->clear(TPixel32::White);
  prepareIconGL(iconSize);

  const TStroke *stroke = m_spline->getStroke();
  assert(stroke);
  if (!stroke) {
    glContext->doneCurrent();
    return TRaster32P();
  }
  TRectD sbbox = stroke->getBBox();

  glColor3d(0, 0, 0);
  double scaleX = 1, scaleY = 1;
  if (sbbox.getLx() > 0.0) scaleX = (double)iconSize.lx / sbbox.getLx();
  if (sbbox.getLy() > 0.0) scaleY = (double)iconSize.ly / sbbox.getLy();
  double scale         = 0.8 * std::min(scaleX, scaleY);
  TPointD centerStroke = 0.5 * (sbbox.getP00() + sbbox.getP11());
  TPointD centerPixmap(iconSize.lx * 0.5, iconSize.ly * 0.5);
  glPushMatrix();
  tglMultMatrix(TScale(scale).place(centerStroke, centerPixmap));
  int n = 50;
  glBegin(GL_LINE_STRIP);
  for (int i = 0; i < n; i++)
    tglVertex(stroke->getPoint((double)i / (double)(n - 1)));
  glEnd();
  glPopMatrix();

  TRaster32P ras(iconSize);
  glContext->getRaster(ras);
  glContext->doneCurrent();
  return ras;
}

//-----------------------------------------------------------------------------

void SplineIconRenderer::runIcon() {
  TRaster32P raster = generateRaster(getIconSize());
  if (raster) setIcon(raster);
}

//=============================================================================

//======================================
//    RasterImageIconRenderer class
//--------------------------------------

class RasterImageIconRenderer final : public IconRenderer {
  TXshSimpleLevelP m_sl;
  TFrameId m_fid;

public:
  RasterImageIconRenderer(const std::string &id, const TDimension &iconSize,
                          TXshSimpleLevelP sl, const TFrameId &fid)
      : IconRenderer(id, iconSize), m_sl(sl), m_fid(fid) {}

  void runIcon() override;
};

//-----------------------------------------------------------------------------

void RasterImageIconRenderer::runIcon() {
  if (!m_sl->isFid(m_fid)) return;

  TImageP image = m_sl->getFrameIcon(m_fid);
  if (!image) return;

  TRasterImageP rimage = (TRasterImageP)image;
  assert(rimage);

  TRaster32P icon(convertToIcon(rimage, getIconSize()));

  if (icon) setIcon(icon);
}

//=============================================================================

//======================================
//    ToonzImageIconRenderer class
//--------------------------------------

class ToonzImageIconRenderer final : public IconRenderer {
  TXshSimpleLevelP m_sl;
  TFrameId m_fid;
  bool m_fitSource;

  TRasterCM32P m_tnzImgIcon;

public:
  ToonzImageIconRenderer(const std::string &id, const TDimension &iconSize,
                         TXshSimpleLevelP sl, const TFrameId &fid,
                         bool fitSource = false)
      : IconRenderer(id, iconSize)
      , m_sl(sl)
      , m_fid(fid)
      , m_fitSource(fitSource)
      , m_tnzImgIcon(0) {}

  void runIcon() override;

  void setIcon_TnzImg(const TRasterCM32P &timgp) { m_tnzImgIcon = timgp; }
  TRasterCM32P getIcon_TnzImg() const { return m_tnzImgIcon; }
};

//-----------------------------------------------------------------------------

void ToonzImageIconRenderer::runIcon() {
  if (!m_sl->isFid(m_fid)) return;

  // A responsive thumbnail or hover needs the original, even if the TLV
  // happens to contain an icon of the requested dimensions.
  TImageP image = m_fitSource
                      ? m_sl->getFrame(m_fid, ImageManager::dontPutInCache, 1)
                      : m_sl->getFrameIcon(m_fid);
  if (!image) return;

  TRasterImageP rimage(image);
  if (rimage) {
    TRaster32P icon(convertToIcon(rimage, getIconSize()));
    if (icon) setIcon(icon);

    return;
  }

  TToonzImageP timage = (TToonzImageP)image;

  TDimension iconSize(getIconSize());
  if (!timage) {
    TRaster32P p(iconSize.lx, iconSize.ly);
    p->fill(TPixelRGBM32::Yellow);
    setIcon(p);

    return;
  }

  TRasterCM32P rasCM32 = timage->getRaster();
  if (!rasCM32.getPointer()) return;

  if (!m_fitSource && rasCM32->getSize() != iconSize) {
    // The icons stored in the tlv file don't have the required size.
    // Fetch the original and iconize it.

    image = m_sl->getFrame(m_fid, ImageManager::dontPutInCache, 0);
    if (!image) return;

    timage = (TToonzImageP)image;
    if (!timage) {
      TRaster32P p(iconSize.lx, iconSize.ly);
      p->fill(TPixelRGBM32::Yellow);
      setIcon(p);

      return;
    }

    rasCM32 = timage->getRaster();
    if (!rasCM32.getPointer()) return;
  }

  if (m_fitSource) {
    // makeIcon reduces each axis independently and cannot enlarge a raster.
    // Let the view center a proportional image, including small drawings.
    const QSize source(rasCM32->getLx(), rasCM32->getLy());
    if (source.isEmpty()) return;
    const QSize fitted = source.scaled(
        QSize(iconSize.lx, iconSize.ly).boundedTo(source), Qt::KeepAspectRatio);
    iconSize = TDimension(qMax(1, fitted.width()), qMax(1, fitted.height()));
  }
  if (rasCM32->getSize() != iconSize) {
    TRasterCM32P auxCM32(iconSize);
    auxCM32->clear();

    TRop::makeIcon(auxCM32, rasCM32);
    rasCM32 = auxCM32;
  }

  if (!m_sl->getPalette()) return;

  setIcon_TnzImg(rasCM32);
}

//=============================================================================

//======================================
//    MeshImageIconRenderer class
//--------------------------------------

// As the vector renderer: the worker draws a copy that the editor cannot
// change, made on the GUI thread when the drawing is in the image cache, or
// built from the file by the worker apart from the cache when it is not.
class MeshImageIconRenderer final : public IconRenderer {
  TMeshImageP m_image;  // The mesh image it draws, if it has a copy of it yet
  TXshSimpleLevelP m_sl;
  TFrameId m_fid;
  int m_frame = 0;
  IconGenerator::Settings m_settings;

public:
  // The copy of the mesh image of a frame that is in the image cache, or none
  static TMeshImageP copyCachedMesh(TXshSimpleLevel *sl, const TFrameId &fid);

  // \p copy is the mesh image of the frame as copyCachedMesh returns it, which
  // renderers of the same frame may share: the worker runs one at a time
  MeshImageIconRenderer(const std::string& id, const TDimension& iconSize,
                        TXshSimpleLevelP sl, const TFrameId& fid,
                        const IconGenerator::Settings& settings,
                        TMeshImageP copy)
      : IconRenderer(id, iconSize)
      , m_image(copy)
      , m_sl(sl)
      , m_fid(fid)
      , m_frame(sl->guessIndex(fid))
      , m_settings(settings) {}

  MeshImageIconRenderer(const std::string &id, const TDimension &iconSize,
                        TXshSimpleLevelP sl, const TFrameId &fid,
                        const IconGenerator::Settings &settings)
      : MeshImageIconRenderer(id, iconSize, sl, fid, settings,
                              copyCachedMesh(sl.getPointer(), fid)) {}

  MeshImageIconRenderer(const std::string &id, const TDimension &iconSize,
                        TMeshImageP image,
                        const IconGenerator::Settings &settings)
      : IconRenderer(id, iconSize)
      , m_image(image)
      , m_sl(0)
      , m_fid(-1)
      , m_settings(settings) {}

  TRaster32P generateRaster(const TDimension &iconSize) const;
  void runIcon() override;
};

//-----------------------------------------------------------------------------

TMeshImageP MeshImageIconRenderer::copyCachedMesh(TXshSimpleLevel *sl,
                                                  const TFrameId &fid) {
  if (!sl->isFid(fid)) return TMeshImageP();
  if (!TImageCache::instance()->isCached(sl->getImageId(fid)))
    return TMeshImageP();
  TMeshImageP mesh = sl->getFrameIcon(fid);
  if (!mesh) return TMeshImageP();
  return TMeshImageP(new TMeshImage(*mesh));
}

//-----------------------------------------------------------------------------

TRaster32P MeshImageIconRenderer::generateRaster(
    const TDimension &iconSize) const {
  TMeshImageP mi = m_image;

  int frame = m_frame;
  if (!mi) {
    assert(m_sl);
    TImageP image = m_sl->getFrameIcon(m_fid, true);
    if (!image) return TRaster32P();

    mi = (TMeshImageP)image;
    if (!mi) return TRaster32P();
  }

  assert(mi);

  return convertToIcon(mi, frame, iconSize, m_settings);
}

//-----------------------------------------------------------------------------

void MeshImageIconRenderer::runIcon() {
  try {
    TRaster32P ras(generateRaster(getIconSize()));

    if (ras) setIcon(ras);
  } catch (...) {
  }
  m_image = TMeshImageP();
}

//=============================================================================

//==================================
//    XsheetIconRenderer class
//----------------------------------

class XsheetIconRenderer final : public IconRenderer {
  TXsheet *m_xsheet;
  int m_row;
  std::map<std::string, TImageP> m_copies;  // Its own copies of the drawings

public:
  XsheetIconRenderer(const std::string &id, const TDimension &iconSize,
                     TXsheet *xsheet, int row = 0)
      : IconRenderer(id, iconSize)
      , m_xsheet(xsheet)
      , m_row(std::max(row, 0)) {
    if (m_xsheet) {
      assert(m_xsheet->getRefCount() > 0);
      m_xsheet->addRef();
      m_copies = copyFrameDrawings(m_xsheet->getScene(), m_xsheet, m_row);
    }
  }

  ~XsheetIconRenderer() {
    if (m_xsheet) m_xsheet->release();
  }
  ToonzScene *sourceScene() const override {
    return m_xsheet ? m_xsheet->getScene() : nullptr;
  }

  static std::string getId(TXshChildLevel *level, int row) {
    return "sub:" + ::to_string(level->getName()) + std::to_string(row);
  }

  // common prefix of the ids of the frames of an xsheet
  static std::string xsheetFramePrefix(const TXsheet *xsheet) {
    return "xshframe:" + std::to_string(reinterpret_cast<uintptr_t>(xsheet)) +
           ":";
  }

  TRaster32P generateRaster(const TDimension &iconSize) const;
  void runIcon() override;
};

//-----------------------------------------------------------------------------

TRaster32P XsheetIconRenderer::generateRaster(
    const TDimension &iconSize) const {
  ToonzScene *scene = m_xsheet->getScene();
  if (!scene) return TRaster32P();
  TDimension res    = iconSize;
  if (QCoreApplication::applicationName() == "ToonzPreview") {
    res = scene->getCurrentCamera()->getRes();
    if (res.lx > iconSize.lx || res.ly > iconSize.ly) {
      double sx = (double)iconSize.lx / res.lx;
      double sy = (double)iconSize.ly / res.ly;

      double s = std::min(sx, sy);
      res.lx   = tround(res.lx * s);
      res.ly   = tround(res.ly * s);
    }
  }
  TRaster32P ras(res);

  TPixel32 bgColor = scene->getProperties()->getBgColor();
  bgColor.m        = 255;
  ras->fill(bgColor);

  // The render caches nothing and does not rasterize the vector levels as the
  // viewer may (see the issue #2862), for this thread only
  findRegionsOfCopies(m_copies);
  ImageIsolation isolation(m_copies);

  // All checks are disabled
  scene->renderFrame(ras, m_row, m_xsheet, false);

  return ras;
}

//-----------------------------------------------------------------------------

void XsheetIconRenderer::runIcon() {
  TRaster32P ras = generateRaster(getIconSize());
  m_copies.clear();
  if (ras) setIcon(ras);
}

//=============================================================================

//================================
//    FileIconRenderer class
//--------------------------------

class FileIconRenderer final : public IconRenderer {
  TFilePath m_path;
  TFrameId m_fid;
  bool m_preview = false;

public:
  FileIconRenderer(const TDimension &iconSize, const TFilePath &path,
                   const TFrameId &fid)
      : IconRenderer(getId(path, fid, iconSize), iconSize)
      , m_path(path)
      , m_fid(fid) {}

  FileIconRenderer(const std::string &previewId, const TDimension &size,
                   const TFilePath &path)
      : IconRenderer(previewId, size)
      , m_path(path)
      , m_fid(TFrameId::NO_FRAME)
      , m_preview(true) {}

  static std::string getId(const TFilePath &path, const TFrameId &fid,
                           const TDimension &iconSize = TDimension(80, 60));

  void runIcon() override;
};

//-----------------------------------------------------------------------------

std::string FileIconRenderer::getId(const TFilePath &path, const TFrameId &fid,
                                    const TDimension &iconSize) {
  std::string type(path.getType());
  std::string id;

  // Backups have individual contents even though they share one extension.
  if (type == "bak" || type == "tab" || type == "tnz" ||
      type == "mesh" ||  // meshes are not currently viewable
      TFileType::isViewable(TFileType::getInfo(path))) {
    std::string fidNumber;
    if (fid != TFrameId::NO_FRAME)
      fidNumber = "frame:" + fid.expand(TFrameId::NO_PAD);
    id = "$:" + ::to_string(path) + fidNumber;
  }

  // All the other types whose icon is the same for file type, get the same id
  // per type.
  else if (type == "tpl")
    id = "$:tpl";
  else if (type == "tzp")
    id = "$:tzp";
  else if (type == "svg")
    id = "$:svg";
  else if (type == "tzu")
    id = "$:tzu";
  else if (TFileType::getInfo(path) == TFileType::AUDIO_LEVEL)
    id = "$:audio";
  else if (type == "scr")
    id = "$:scr";
  else if (type == "mpath")
    id = "$:mpath";
  else if (type == "curve")
    id = "$:curve";
  else if (type == "cln")
    id = "$:cln";
  else if (type == "tnzbat" || type == "xdts" || type == "js" ||
           type == "json" || type == "psd")
    id = "$:" + type;
  else
    id = "$:unknown";

  if (iconSize.lx != 80 || iconSize.ly != 60)
    id +=
        "_r_" + std::to_string(iconSize.lx) + "x" + std::to_string(iconSize.ly);
  return id;
}

//-----------------------------------------------------------------------------

TRaster32P IconGenerator::generateVectorFileIcon(const TFilePath &path,
                                                 const TDimension &iconSize,
                                                 const TFrameId &fid) {
  TLevelReaderP lr(path);
  TLevelP level = lr->loadInfo();
  if (level->begin() == level->end()) return TRaster32P();
  TFrameId frameId = fid;
  if (fid == TFrameId::NO_FRAME) frameId = level->begin()->first;
  TImageP img      = lr->getFrameReader(frameId)->load();
  TVectorImageP vi = img;
  if (!vi) return TRaster32P();
  vi->setPalette(level->getPalette());
  VectorImageIconRenderer vir("", iconSize, vi.getPointer(),
                              IconGenerator::Settings());
  return vir.generateRaster(iconSize);
}

//-----------------------------------------------------------------------------

TRaster32P IconGenerator::generateRasterFileIcon(const TFilePath &path,
                                                 const TDimension &iconSize,
                                                 const TFrameId &fid) {
  TImageP img;

  try {
    // Attempt image reading
    TLevelReaderP lr(path);
    TLevelP level = lr->loadInfo();

    if (level->begin() == level->end()) return TRaster32P();

    TFrameId frameId = fid;
    if (fid == TFrameId::NO_FRAME)  // In case no frame was specified, pick the
      frameId = level->begin()->first;  // first level frame

    // A single raster has no frame component to substitute. Going through
    // withFrame(NO_FRAME) can turn e.g. drawing.v2.png into drawing.png.
    const bool singleImage = frameId.isNoFrame() && TFileType::getInfo(path) ==
                                                        TFileType::RASTER_IMAGE;
    TImageReaderP ir =
        singleImage ? TImageReaderP(path) : lr->getFrameReader(frameId);

    if (const TImageInfo *ii = ir->getImageInfo()) {
      int shrinkX = ii->m_lx / iconSize.lx;
      int shrinkY = ii->m_ly / iconSize.ly;
      int shrink  = shrinkX < shrinkY ? shrinkX : shrinkY;

      if (shrink > 1) ir->setShrink(shrink);
    }
    bool isDll = QCoreApplication::applicationName() == "ToonzPreview";
    // loadIcon() is only sharp enough for small thumbs.
    const bool tlvSmallIcon = toUpper(path.getType()) == "TLV" && !isDll &&
                              iconSize.lx <= 80 && iconSize.ly <= 60;
    img = tlvSmallIcon ? ir->loadIcon() : ir->load();
  } catch (...) {
  }

  // Extract a 32-bit fullcolor raster from img
  TRaster32P ras32;

  if (TRasterImageP ri = img) {
    ras32 = ri->getRaster();

    if (!ras32) {
      if (TRasterGR8P rasGR8 = ri->getRaster()) {
        TRaster32P raux(rasGR8->getSize());
        TRop::convert(raux, rasGR8);
        ras32 = raux;
      }
    }
  } else if (TToonzImageP ti = img) {
    TRasterCM32P auxRaster = ti->getRaster();
    TRaster32P dstRaster(auxRaster->getSize());

    if (TPaletteP plt = ti->getPalette())
      TRop::convert(dstRaster, auxRaster, plt, false);
    else
      dstRaster->fill(TPixel32::Magenta);
    ras32 = TRaster32P(dstRaster->getLx(), dstRaster->getLy());
    ras32->fill(TPixel32::White);
    TRop::over(ras32, dstRaster);
  }

  if (!ras32) return TRaster32P();

  /*
// NOTE: The following was possible with the old Qt version 4.3.3 - but in the
new 4.5.0
// it's not: 'It is not safe to use QPixmaps outside the GUI thread'...
TRaster32P icon;
{
QPixmap p(rasterToQPixmap(ras32));
icon = rasterFromQPixmap(
  scalePixmapKeepingAspectRatio(p, QSize(iconSize.lx, iconSize.ly),
Qt::transparent)
  , false);
}
*/

  double sx = double(iconSize.lx) / ras32->getLx();
  double sy = double(iconSize.ly) / ras32->getLy();
  double sc = std::min(sx, sy);

  TDimension finalIconSize(std::max(1, tround(ras32->getLx() * sc)),
                           std::max(1, tround(ras32->getLy() * sc)));

  TRaster32P icon(finalIconSize);

  TAffine aff = TScale(sc).place(ras32->getCenterD(), icon->getCenterD());

  icon->fill(TPixel32::White);

  const TRop::ResampleFilterType filter = (iconSize.lx > 80 || iconSize.ly > 60)
                                              ? TRop::Triangle
                                              : TRop::ClosestPixel;
  TRop::resample(icon, ras32, aff, filter);

  if (icon) {
    if (::isUnpremultiplied(icon))  // APPALLING. I'm not touching this, but
      TRop::premultiply(
          icon);  // YOU JUST CAN'T TELL IF AN IMAGE IS PREMULTIPLIED
                  // OR NOT BY SCANNING ITS PIXELS.
                  // You either know it FOR A GIVEN, or you don't...      >_<
    TRectI srcBBoxI = ras32->getBounds();
    TRectD srcBBoxD = aff * TRectD(srcBBoxI.x0, srcBBoxI.y0, srcBBoxI.x1 + 1,
                                   srcBBoxI.y1 + 1);

    TRect bbox = TRect(tfloor(srcBBoxD.x0), tceil(srcBBoxD.y0) - 1,
                       tfloor(srcBBoxD.x1), tceil(srcBBoxD.y1) - 1);

    bbox = (bbox * icon->getBounds())
               .enlarge(-1);  // Add a 1 pixel transparent margin - this
    // if (bbox.getLx() > 0 &&
    //     bbox.getLy() > 0)  // way the actual content doesn't look trimmed.
    //   ::makeChessBackground(icon->extract(bbox));
  } else
    icon->fill(TPixel32(255, 0, 0));

  return icon;
}
//-----------------------------------------------------------------------------

TRaster32P IconGenerator::generateSplineFileIcon(const TFilePath &path,
                                                 const TDimension &iconSize) {
  TStageObjectSpline *spline = new TStageObjectSpline();
  TIStream is(path);
  spline->loadData(is);
  SplineIconRenderer sr("", iconSize, spline);
  TRaster32P icon = sr.generateRaster(iconSize);
  delete spline;
  return icon;
}

//-----------------------------------------------------------------------------

TRaster32P IconGenerator::generateMeshFileIcon(const TFilePath &path,
                                               const TDimension &iconSize,
                                               const TFrameId &fid) {
  TLevelReaderP lr(path);
  TLevelP level = lr->loadInfo();
  if (level->begin() == level->end()) return TRaster32P();

  TFrameId frameId = fid;
  if (fid == TFrameId::NO_FRAME) frameId = level->begin()->first;

  TMeshImageP mi = lr->getFrameReader(frameId)->load();
  if (!mi) return TRaster32P();

  MeshImageIconRenderer mir("", iconSize, mi.getPointer(),
                            IconGenerator::Settings());
  return mir.generateRaster(iconSize);
}

//-----------------------------------------------------------------------------

TRaster32P IconGenerator::generateSceneFileIcon(const TFilePath &path,
                                                const TDimension &iconSize,
                                                int row) {
  if (row == 0 || row == TFrameId::NO_FRAME - 1) {
    TFilePath iconPath =
        path.getParentDir() + "sceneIcons" + (path.getWideName() + L" .png");
    return generateRasterFileIcon(iconPath, iconSize, TFrameId::NO_FRAME);
  } else {
    if (row < 0) row = 0;
    // obsolete
    ToonzScene scene;
    try {
      scene.setIsLoading(true);
      scene.loadNoResources(path);
      // Headless thumbnail processes need not have an installed Sandbox.
      // loadNoResources leaves the scene path empty when it cannot resolve a
      // project, without reading the TNZ. Load that standalone scene using the
      // existing empty-project asset rules ($scenefolder and relative aliases).
      // Normal project loading and all thrown parse/project errors stay intact.
      if (scene.getScenePath().isEmpty()) scene.loadTnzFile(path);
      // Read the backup above, but expand $scenename and $scenepath for
      // its drawings exactly as the original scene would.
      const QString original = BrowserBackup::originalName(path.getQString());
      if (!original.isEmpty()) scene.setScenePath(TFilePath(original));
      scene.loadResources(false);
      scene.setIsLoading(false);
    } catch (...) {
      scene.setIsLoading(false);
      scene.clear();
      return TRaster32P();
    }
    XsheetIconRenderer ir("", iconSize, scene.getXsheet(), row);
    return ir.generateRaster(iconSize);
  }
}

//-----------------------------------------------------------------------------

namespace {

// Some native readers select their decoder from the filename. Give them a
// private, correctly suffixed name without touching the original's directory.
bool stagePreviewFile(const QString &source, const QString &target) {
  const QFileInfo info(source);
  if (!info.isFile() || info.isSymLink()) return false;

  // Removing a read-only hard link on Windows can change the shared file's
  // permissions. Use a private copy in that case.
  if (info.isWritable()) {
    std::error_code error;
    std::filesystem::create_hard_link(source.toStdU16String(),
                                      target.toStdU16String(), error);
    if (!error) return true;
  }

  // A temp directory on a different volume cannot share a hard link. Don't
  // copy an unbounded movie or level just to show its thumbnail.
  constexpr qint64 maxCopyBytes = 128 * 1024 * 1024;
  return info.size() <= maxCopyBytes && QFile::copy(source, target);
}

TRaster32P readLevelIcon(const TFilePath &path, const TDimension &size,
                         const TFrameId &fid) {
  if (path.getType() == "svg") {
    QSvgRenderer renderer(path.getQString());
    if (!renderer.isValid()) return {};
    QSize bounds = renderer.defaultSize();
    if (bounds.isEmpty()) bounds = renderer.viewBox().size();
    if (bounds.isEmpty()) return {};
    bounds.scale(size.lx, size.ly, Qt::KeepAspectRatio);
    QImage image(bounds.expandedTo(QSize(1, 1)), QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    renderer.render(&painter);
    painter.end();
    return rasterFromQImage(image);
  }
  if (path.getType() == "pli")
    return IconGenerator::generateVectorFileIcon(path, size, fid);
  if (path.getType() == "mesh")
    return IconGenerator::generateMeshFileIcon(path, size, fid);
  return IconGenerator::generateRasterFileIcon(path, size, fid);
}

TRaster32P readBackupIcon(const TFilePath &backup, const TFilePath &original,
                          const TDimension &size, const TFrameId &fid) {
  const QString source    = backup.getQString();
  const std::string type  = original.getType();
  const QByteArray format = QByteArray::fromStdString(type);
  // Read common images directly, including a single numbered frame. Never
  // ask a sequence reader to find the first frame in the live directory.
  if (fid == TFrameId::NO_FRAME &&
      QImageReader::supportedImageFormats().contains(format)) {
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QImageReader reader(&file, format);
    reader.setAutoDetectImageFormat(false);
    const QSize bounds(size.lx, size.ly);
    const QSize dimensions = reader.size();
    if (!dimensions.isEmpty())
      reader.setScaledSize(dimensions.scaled(bounds, Qt::KeepAspectRatio)
                               .expandedTo(QSize(1, 1)));
    const QImage image = reader.read();
    if (!image.isNull())
      return rasterFromQImage(image.convertToFormat(QImage::Format_ARGB32));
  }

  QTemporaryDir temp;
  if (!temp.isValid()) return {};
  const QString staged =
      temp.filePath("preview." + QString::fromStdString(type));
  if (!stagePreviewFile(source, staged)) return {};
  if (type == "tlv" || type == "tzl") {
    // The palette lives outside a Toonz raster level.
    const QString palette = original.withNoFrame().withType("tpl").getQString();
    const QString saved   = palette + ".bak";
    stagePreviewFile(QFileInfo::exists(saved) ? saved : palette,
                     temp.filePath("preview.tpl"));
  }
  return readLevelIcon(TFilePath(staged), size, fid);
}

}  // namespace

void FileIconRenderer::runIcon() {
  TDimension iconSize(getIconSize());
  const QSize qSize(iconSize.lx, iconSize.ly);

  // Hover requests never use the small cached thumbnail or a file-type icon.
  if (m_preview) {
    try {
      if (m_path.getType() == "bak") {
        const TFilePath original(
            BrowserBackup::originalName(m_path.getQString()));
        setIcon(readBackupIcon(m_path, original, iconSize, m_fid));
      } else {
        setIcon(readLevelIcon(m_path, iconSize, m_fid));
      }
    } catch (...) {
      // Missing and unreadable levels leave the ordinary text tooltip.
    }
    return;
  }

  auto setSvgDecoration = [this, &qSize](const QString &svgPath) {
    QImage img =
        svgToImage(svgPath, qSize, Qt::KeepAspectRatio, Qt::transparent);
    if (!img.isNull()) setIcon(rasterFromQImage(img, false));
  };
  auto setRasterDecoration = [this, &qSize](const QString &imgPath) {
    QImage img(imgPath);
    if (img.isNull()) return;
    if (img.size() != qSize)
      img = img.scaled(qSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    setIcon(rasterFromQImage(img.convertToFormat(QImage::Format_ARGB32)));
  };

  try {
    TRaster32P iconRaster;
    const bool backup = m_path.getType() == "bak";
    const TFilePath original =
        backup ? TFilePath(BrowserBackup::originalName(m_path.getQString()))
               : m_path;
    const std::string type = original.getType();

    if (backup && (type == "tnz" || type == "tab")) {
      // Scene backups don't include the sceneIcons PNG. The live scene's
      // thumbnail may depict a later save, so show a scene icon instead.
      const QImage scene = svgToImage(":Resources/browser_scene_close.svg",
                                      QSize(iconSize.lx, iconSize.ly));
      if (!scene.isNull()) iconRaster = rasterFromQImage(scene, false);
    } else if (type == "tnz" || type == "tab")
      iconRaster = IconGenerator::generateSceneFileIcon(m_path, iconSize,
                                                        m_fid.getNumber() - 1);
    else if (type == "tpl") {
      setSvgDecoration(QStringLiteral(":Resources/paletteicon.svg"));
      return;
    } else if (type == "tzp") {
      setRasterDecoration(QStringLiteral(":Resources/tzpicon.png"));
      return;
    } else if (type == "svg") {
      setSvgDecoration(getIconPath("svg_icon"));
      return;
    } else if (type == "tzu") {
      setRasterDecoration(QStringLiteral(":Resources/tzuicon.png"));
      return;
    } else if (TFileType::getInfo(original) == TFileType::AUDIO_LEVEL) {
      setSvgDecoration(getIconPath("audio_icon"));
      return;
    } else if (type == "scr") {
      setRasterDecoration(QStringLiteral(":Resources/savescreen.png"));
      return;
    } else if (type == "psd") {
      setSvgDecoration(getIconPath("psd_icon"));
      return;
    } else if (type == "pli" || type == "mesh" || type == "tlv" ||
               TFileType::isViewable(TFileType::getInfo(original)))
      iconRaster = backup ? readBackupIcon(m_path, original, iconSize, m_fid)
                          : readLevelIcon(m_path, iconSize, m_fid);
    else if (type == "mpath") {
      setSvgDecoration(getIconPath("motionpath_icon"));
      return;
    } else if (type == "curve") {
      setSvgDecoration(getIconPath("curve_icon"));
      return;
    } else if (type == "cln") {
      setSvgDecoration(getIconPath("cleanup_icon"));
      return;
    } else if (type == "tnzbat") {
      setSvgDecoration(getIconPath("tasklist_icon"));
      return;
    } else if (type == "xdts") {
      setSvgDecoration(getIconPath("xdts_icon"));
      return;
    } else if (type == "js") {
      setSvgDecoration(getIconPath("script_icon"));
      return;
    } else if (type == "json") {
      setSvgDecoration(getIconPath("json_icon"));
      return;
    }

    else {
      setSvgDecoration(getIconPath("unknown_icon"));
      return;
    }
    if (!iconRaster) {
      setSvgDecoration(getIconPath("broken_icon"));
      return;
    }
    setIcon(iconRaster);
  } catch (const TImageVersionException &) {
    setSvgDecoration(getIconPath("unknown_icon"));
  } catch (...) {
    setSvgDecoration(getIconPath("broken_icon"));
  }
}

//=============================================================================

//================================
//    SceneIconRenderer class
//--------------------------------

class SceneIconRenderer final : public IconRenderer {
  ToonzScene *m_toonzScene;
  std::map<std::string, TImageP> m_copies;  // Its own copies of the drawings

public:
  SceneIconRenderer(const TDimension &iconSize, ToonzScene *scene)
      : IconRenderer(getId(), iconSize)
      , m_toonzScene(scene)
      , m_copies(copyFrameDrawings(scene, scene ? scene->getXsheet() : nullptr,
                                   0)) {}

  static std::string getId() { return "currentScene"; }
  ToonzScene *sourceScene() const override { return m_toonzScene; }

  void runIcon() override;
  TRaster32P generateIcon(const TDimension &iconSize) const;
};

//-----------------------------------------------------------------------------

TRaster32P SceneIconRenderer::generateIcon(const TDimension &iconSize) const {
  TRaster32P ras(iconSize);

  TPixel32 bgColor = m_toonzScene->getProperties()->getBgColor();
  bgColor.m        = 255;
  ras->fill(bgColor);

  findRegionsOfCopies(m_copies);
  ImageIsolation isolation(m_copies);
  m_toonzScene->renderFrame(ras, 0, 0, false);

  return ras;
}

//-----------------------------------------------------------------------------

void SceneIconRenderer::runIcon() {
  setIcon(generateIcon(getIconSize()));
  m_copies.clear();
}

//=============================================================================

//===================================
//
//    IconGenerator class
//
//-----------------------------------

IconGenerator::IconGenerator()
    : m_executor(new TThread::Executor)
    , m_resumeNotification(new QTimer(this))
    , m_iconSize(FilmstripIconSize) {
  m_executor->setMaxActiveTasks(1);  // Only one thread to render icons...
  m_executor->setDedicatedThreads(true);
  m_resumeNotification->setSingleShot(true);
  m_resumeNotification->setInterval(0);
  connect(m_resumeNotification, &QTimer::timeout, this,
          &IconGenerator::notifyIconGenerated);
}

//-----------------------------------------------------------------------------

IconGenerator::~IconGenerator() {}

//-----------------------------------------------------------------------------

IconGenerator *IconGenerator::instance() {
  bool isShellExtension = false;
  if (QCoreApplication::instance()) {
    if (QCoreApplication::applicationName() == "ToonzPreview") {
      isShellExtension = true;
    }
  }
  if (isShellExtension) {
    static IconGenerator *_instance = new IconGenerator();
    return _instance;
  }
  static IconGenerator _instance;
  return &_instance;
}

//-----------------------------------------------------------------------------

void IconGenerator::setFilmstripIconSize(const TDimension &dim) {
  FilmstripIconSize = dim;
}

//-----------------------------------------------------------------------------

TDimension IconGenerator::getIconSize() const { return FilmstripIconSize; }

//-----------------------------------------------------------------------------

TOfflineGL *IconGenerator::getOfflineGLContext(const TDimension &minSize) {
  const TDimension requiredSize(
      std::max(minSize.lx, std::max(FilmstripIconSize.lx, IconSize.lx)),
      std::max(minSize.ly, std::max(FilmstripIconSize.ly, IconSize.ly)));

  TOfflineGL *context = m_contexts.localData();
  // One context per rendering thread
  if (!context) {
    context = new TOfflineGL(requiredSize);
    m_contexts.setLocalData(context);
    return context;
  }

  const TDimension actualSize = context->getSize();
  if (actualSize.lx < requiredSize.lx || actualSize.ly < requiredSize.ly) {
    // Destroy the old FBO before the replacement context becomes current.
    m_contexts.setLocalData(nullptr);
    context = new TOfflineGL(requiredSize);
    m_contexts.setLocalData(context);
  }

  return context;
}
//-----------------------------------------------------------------------------

void IconGenerator::addTask(const std::string &id,
                            TThread::RunnableP iconRenderer) {
  if (m_shuttingDown || m_sceneChangePaused) return;
  auto *renderer = static_cast<IconRenderer *>(iconRenderer.getPointer());
  // Admission occurs on the GUI thread. Synchronous file-icon rendering owns
  // its detached scene and never enters this registry from a worker.
  renderer->retainSourceScene();
  renderer->requestId() = ++m_nextRequest;
  bool accepted = false;
  try {
#ifdef BUILD_UI_PORT_TESTS
    renderer->setTestHook(taskTestHook);
#endif
    m_admittedRequests.emplace(renderer->requestId(), iconRenderer);
    m_pendingRequests[id] = renderer->requestId();
    iconsMap.insert(id);
    m_executor->addTask(iconRenderer, accepted);
  } catch (...) {
    // Scheduling can throw after queue publication. Withdraw an idle task;
    // an already running task must keep its token and complete normally.
    if (accepted && !m_executor->withdrawQueuedTask(iconRenderer)) return;
    if (isCurrentRequest(iconRenderer)) removeIcon(id);
    finishRequest(iconRenderer, false);
    throw;
  }
}

quint64 IconGenerator::pendingIconRequest(TXshSimpleLevel *sl,
                                         const TFrameId &fid, bool filmStrip) const {
  if (!sl) return 0;
  const auto id = filmstripIconBaseId(sl, fid) + (filmStrip ? "" : "_small");
  const auto pending = m_pendingRequests.find(id);
  return pending == m_pendingRequests.end() ? 0 : pending->second;
}

quint64 IconGenerator::requestIcon(TXshSimpleLevel *sl, const TFrameId &fid,
                                  bool filmStrip) {
  if (!sl || m_shuttingDown || m_sceneChangePaused) return 0;
  // The shared cache can evict a completed raster while retaining its key.
  // Revive that key only for an explicit request, never for a cache probe.
  if (!pendingIconRequest(sl, fid, filmStrip)) {
    const auto id = filmstripIconBaseId(sl, fid) + (filmStrip ? "" : "_small");
    QPixmap image;
    if (::getIcon(id, image, sl) && image.isNull()) removeIcon(id);
  }
  getIcon(sl, fid, filmStrip);
  return pendingIconRequest(sl, fid, filmStrip);
}

bool IconGenerator::isCurrentRequest(TThread::RunnableP runnable) const {
  auto *renderer = static_cast<IconRenderer *>(runnable.getPointer());
  const auto current = m_pendingRequests.find(renderer->getId());
  return !renderer->completed() && current != m_pendingRequests.end() &&
         current->second == renderer->requestId();
}

void IconGenerator::finishRequest(TThread::RunnableP runnable, bool generated) {
  auto *renderer = static_cast<IconRenderer *>(runnable.getPointer());
  if (renderer->completed()) return;
  if (isCurrentRequest(runnable)) m_pendingRequests.erase(renderer->getId());
  renderer->completed() = true;
  m_admittedRequests.erase(renderer->requestId());
  emit iconRequestFinished(renderer->requestId(), generated);
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getIcon(TXshLevel *xl, const TFrameId &fid,
                               bool filmStrip, bool onDemand) {
  if (!xl) return QPixmap();

  if (TXshChildLevel *cl = xl->getChildLevel()) {
    if (filmStrip) return QPixmap();

    std::string id = XsheetIconRenderer::getId(cl, fid.getNumber() - 1);
    QPixmap pix;
    if (::getIcon(id, pix)) return pix;

    if (onDemand) return pix;

    TDimension iconSize = TDimension(80, 60);

    // The icon must be calculated - add an IconRenderer task.
    // storeIcon(id, QPixmap());   //It was automatically added by the former
    // access
    addTask(id, new XsheetIconRenderer(id, iconSize, cl->getXsheet(),
                                        fid.getNumber() - 1));
  }

  if (TXshSimpleLevel *sl = xl->getSimpleLevel()) {
    // make thumbnails for cleanup preview and cameratest to be the same as
    // normal TLV
    int status = sl->getFrameStatus(fid);
    std::string id = filmstripIconBaseId(sl, fid);

    if (!filmStrip) id += "_small";

    QPixmap pix;
    if (::getIcon(id, pix, xl->getSimpleLevel())) return pix;

    if (onDemand) return pix;

    // Disable transparency check for cast and xsheet icons
    const Settings settings = filmStrip ? m_settings : Settings();

    TDimension iconSize = filmStrip ? m_iconSize : TDimension(80, 60);

    // storeIcon(id, QPixmap());

    int type = sl->getType();
    switch (type) {
    case SVG_XSHLEVEL:
    case OVL_XSHLEVEL:
    case TZI_XSHLEVEL:
      addTask(id, new RasterImageIconRenderer(id, iconSize, sl, fid));
      break;
    case PLI_XSHLEVEL:
      addTask(id,
              new VectorImageIconRenderer(id, iconSize, sl, fid, settings));
      break;
    case TZP_XSHLEVEL:
      // Yep, we could have rasters, due to a cleanupping process
      if (status == TXshSimpleLevel::Scanned)
        addTask(id, new RasterImageIconRenderer(id, iconSize, sl, fid));
      else
        addTask(id, new ToonzImageIconRenderer(id, iconSize, sl, fid));
      break;
    case MESH_XSHLEVEL:
      addTask(id, new MeshImageIconRenderer(id, iconSize, sl, fid, settings));
      break;
    default:
      addTask(id, new NoImageIconRenderer(id, iconSize));
      break;
    }
  }

  return QPixmap();
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getSizedIcon(TXshLevel *xl, const TFrameId &fid,
                                    std::string newId, TDimension dim) {
  if (!xl) return QPixmap();

  if (TXshChildLevel *cl = xl->getChildLevel()) {
    // One icon for each size, kept by the frame so that it is removed with it
    const std::string baseId =
        XsheetIconRenderer::getId(cl, fid.getNumber() - 1);
    TDimension iconSize = TDimension(80, 60);
    if (dim != TDimension(0, 0)) {
      iconSize = dim;
    }
    const std::string id = responsiveIconKey(baseId, iconSize, 0);
    retainResponsiveIcon(baseId, id);

    QPixmap pix;
    if (::getIcon(id, pix)) return pix;

    // if (onDemand) return pix;

    // The icon must be calculated - add an IconRenderer task.
    // storeIcon(id, QPixmap());   //It was automatically added by the former
    // access
    addTask(id, new XsheetIconRenderer(id, iconSize, cl->getXsheet(),
                                        fid.getNumber() - 1));
  }

  if (TXshSimpleLevel *sl = xl->getSimpleLevel()) {
    // make thumbnails for cleanup preview and cameratest to be the same as
    // normal TLV
    std::string id;
    int status = sl->getFrameStatus(fid);
    if (sl->getType() == TZP_XSHLEVEL &&
        status & TXshSimpleLevel::CleanupPreview) {
      sl->setFrameStatus(fid, status & ~TXshSimpleLevel::CleanupPreview);
      id = sl->getIconId(fid);
      sl->setFrameStatus(fid, status);
    } else
      id = sl->getIconId(fid);

    id += newId;

    QPixmap pix;
    if (::getIcon(id, pix, sl)) {
      if (!pix.isNull() || m_pendingRequests.count(id)) return pix;
      removeIcon(id);
    }

    // if (onDemand) return pix;

    IconGenerator::Settings oldSettings = m_settings;

    // Disable transparency check for cast and xsheet icons
    // if (!filmStrip) m_settings = IconGenerator::Settings();

    TDimension iconSize = TDimension(80, 60);
    if (dim != TDimension(0, 0)) {
      iconSize = dim;
    }

    // storeIcon(id, QPixmap());

    int type = sl->getType();
    switch (type) {
    case SVG_XSHLEVEL:
    case OVL_XSHLEVEL:
    case TZI_XSHLEVEL:
      addTask(id, new RasterImageIconRenderer(id, iconSize, sl, fid));
      break;
    case PLI_XSHLEVEL:
      addTask(id,
              new VectorImageIconRenderer(id, iconSize, sl, fid, m_settings));
      break;
    case TZP_XSHLEVEL:
      // Yep, we could have rasters, due to a cleanupping process
      if (status == TXshSimpleLevel::Scanned)
        addTask(id, new RasterImageIconRenderer(id, iconSize, sl, fid));
      else
        addTask(id, new ToonzImageIconRenderer(id, iconSize, sl, fid,
                                               !newId.empty()));
      break;
    case MESH_XSHLEVEL:
      addTask(id, new MeshImageIconRenderer(id, iconSize, sl, fid, m_settings));
      break;
    default:
      assert(false);
      break;
    }

    m_settings = oldSettings;
  }

  return QPixmap();
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getResponsiveIcon(TXshLevel *xl, const TFrameId &fid,
                                         const TDimension &dim) {
  if (!xl) return QPixmap();
  TXshSimpleLevel *sl = xl->getSimpleLevel();
  if (!sl) return QPixmap();

  const std::string baseId = filmstripIconBaseId(sl, fid);
  const std::string key =
      responsiveIconKey(baseId, dim, sl->getRenumberCount());
  retainResponsiveIcon(baseId, key);
  return getSizedIcon(xl, fid, key.substr(baseId.size()), dim);
}

//-----------------------------------------------------------------------------

void IconGenerator::invalidate(TXshLevel *xl, const TFrameId &fid,
                               bool onlyFilmStrip) {
  if (!xl) return;

  if (TXshSimpleLevel *sl = xl->getSimpleLevel()) {
    std::string id = sl->getIconId(fid);
    removeResponsiveSizedIcons(filmstripIconBaseId(sl, fid));

    int type = sl->getType();

    // The film strip and the small icon of a drawing draw one copy of it
    TVectorImageP vectorCopy;
    TMeshImageP meshCopy;

    switch (type) {
    case SVG_XSHLEVEL:
    case OVL_XSHLEVEL:
    case TZI_XSHLEVEL:
      addTask(id, new RasterImageIconRenderer(id, getIconSize(), sl, fid));
      break;
    case PLI_XSHLEVEL:
      removeIcon(id);
      vectorCopy = VectorImageIconRenderer::copyCachedDrawing(sl, fid);
      addTask(id, new VectorImageIconRenderer(id, getIconSize(), sl, fid,
                                              m_settings, vectorCopy));
      break;
    case TZP_XSHLEVEL:
      if (sl->getFrameStatus(fid) == TXshSimpleLevel::Scanned)
        addTask(id, new RasterImageIconRenderer(id, getIconSize(), sl, fid));
      else
        addTask(id, new ToonzImageIconRenderer(id, getIconSize(), sl, fid));
      break;
    case MESH_XSHLEVEL:
      meshCopy = MeshImageIconRenderer::copyCachedMesh(sl, fid);
      addTask(id, new MeshImageIconRenderer(id, getIconSize(), sl, fid,
                                            m_settings, meshCopy));
      break;
    default:
      addTask(id, new NoImageIconRenderer(id, getIconSize()));
      break;
    }

    if (onlyFilmStrip) return;

    id += "_small";
    if (iconsMap.find(id) == iconsMap.end()) return;

    // Not-filmstrip icons disable all checks
    IconGenerator::Settings oldSettings = m_settings;
    m_settings.m_transparencyCheck      = false;
    m_settings.m_inkIndex               = -1;
    m_settings.m_paintIndex             = -1;
    m_settings.m_blackBgCheck           = false;

    switch (type) {
    case SVG_XSHLEVEL:
    case OVL_XSHLEVEL:
    case TZI_XSHLEVEL:
      addTask(id, new RasterImageIconRenderer(id, TDimension(80, 60), sl, fid));
      break;
    case PLI_XSHLEVEL:
      addTask(id, new VectorImageIconRenderer(id, TDimension(80, 60), sl, fid,
                                              m_settings, vectorCopy));
      break;
    case TZP_XSHLEVEL:
      if (sl->getFrameStatus(fid) == TXshSimpleLevel::Scanned)
        addTask(id,
                new RasterImageIconRenderer(id, TDimension(80, 60), sl, fid));
      else
        addTask(id,
                new ToonzImageIconRenderer(id, TDimension(80, 60), sl, fid));
      break;
    case MESH_XSHLEVEL:
      addTask(id, new MeshImageIconRenderer(id, TDimension(80, 60), sl, fid,
                                            m_settings, meshCopy));
      break;
    default:
      addTask(id, new NoImageIconRenderer(id, TDimension(80, 60)));
      break;
    }

    m_settings = oldSettings;
  } else if (TXshChildLevel *cl = xl->getChildLevel()) {
    if (onlyFilmStrip) return;

    std::string id = XsheetIconRenderer::getId(cl, fid.getNumber() - 1);
    removeIcon(id);
    removeResponsiveSizedIcons(id);

    getIcon(xl, fid, false);
  }
}

//-----------------------------------------------------------------------------

void IconGenerator::remove(TXshLevel *xl, const TFrameId &fid,
                           bool onlyFilmStrip) {
  if (!xl) return;
  if (TXshSimpleLevel *sl = xl->getSimpleLevel()) {
    std::string id(sl->getIconId(fid));

    removeIcon(id);
    removeResponsiveSizedIcons(filmstripIconBaseId(sl, fid));
    if (!onlyFilmStrip) removeIcon(id + "_small");
  } else {
    TXshChildLevel *cl = xl->getChildLevel();
    if (cl && !onlyFilmStrip) {
      const std::string id = XsheetIconRenderer::getId(cl, fid.getNumber() - 1);
      removeIcon(id);
      removeResponsiveSizedIcons(id);
    }
  }
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getIcon(TStageObjectSpline *spline) {
  if (!spline) return QPixmap();
  std::string iconName = spline->getIconId();

  QPixmap pix;
  if (::getIcon(iconName, pix)) return pix;

  // storeIcon(id, QPixmap());
  addTask(iconName, new SplineIconRenderer(iconName, getIconSize(), spline));

  return QPixmap();
}

//-----------------------------------------------------------------------------

void IconGenerator::invalidate(TStageObjectSpline *spline) {
  if (!spline) return;
  std::string iconName = spline->getIconId();
  removeIcon(iconName);

  addTask(iconName, new SplineIconRenderer(iconName, getIconSize(), spline));
}

//-----------------------------------------------------------------------------

void IconGenerator::remove(TStageObjectSpline *spline) {
  if (!spline) return;
  std::string iconName = spline->getIconId();
  removeIcon(iconName);
}

//-----------------------------------------------------------------------------

namespace {

std::string sizedFileIconSuffix(const std::string &id) {
  const size_t pos = id.rfind("_r_");
  if (pos == std::string::npos) return std::string();
  auto skipDigits = [&id](size_t i) {
    const size_t start = i;
    while (i < id.size() && id[i] >= '0' && id[i] <= '9') ++i;
    return i == start ? std::string::npos : i;
  };
  size_t i = skipDigits(pos + 3);
  if (i == std::string::npos || i >= id.size() || id[i] != 'x')
    return std::string();
  i = skipDigits(i + 1);
  return i == id.size() ? id.substr(pos) : std::string();
}

void removeSizedFileIcons(const std::string &baseId) {
  const std::string prefix = baseId + "_r_";
  std::vector<std::string> toRemove;
  for (auto it = iconsMap.lower_bound(prefix);
       it != iconsMap.end() && it->compare(0, prefix.size(), prefix) == 0; ++it)
    if (it->rfind("_r_") == baseId.size() && !sizedFileIconSuffix(*it).empty())
      toRemove.push_back(*it);
  for (const std::string &key : toRemove) removeIcon(key);
}

}  // namespace

//-----------------------------------------------------------------------------

void IconGenerator::requestLevelPreview(
    QObject *receiver, const TFilePath &path, TXshSimpleLevel *level,
    const TDimension &size, std::function<void(const QPixmap &)> done) {
  if (!receiver || !done) return;
  if (m_shuttingDown || m_sceneChangePaused || size.lx <= 0 || size.ly <= 0) {
    done(QPixmap());
    return;
  }

  // A fresh key keeps the result independent of grid sizes and of newer
  // hovers over the same file. The job follows normal scene-change drains.
  const std::string suffix = "_hover_" + std::to_string(m_nextRequest + 1);
  std::string id;
  if (level) {
    const TFrameId fid =
        level->hasCastCover() && level->isFid(level->getCastCover())
            ? level->getCastCover()
            : level->getFirstFid();
    id = filmstripIconBaseId(level, fid) + suffix;
    getSizedIcon(level, fid, suffix, size);
  } else {
    id = "$:" + suffix;
    addTask(id, new FileIconRenderer(id, size, path));
  }
  auto it = m_pendingRequests.find(id);
  if (it == m_pendingRequests.end()) {
    removeIcon(id);
    done(QPixmap());
    return;
  }
  const quint64 request = it->second;
  connect(receiver, &QObject::destroyed, this, [id]() { removeIcon(id); });
  connect(this, &IconGenerator::iconRequestFinished, receiver,
          [id, request, level, done](quint64 token, bool generated) {
            if (token != request) return;
            QPixmap pixmap;
            if (generated) ::getIcon(id, pixmap, level);
            removeIcon(id);
            done(pixmap);
          });
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getIcon(const TFilePath &path, const TFrameId &fid) {
  return getSizedIcon(path, TDimension(80, 60), fid);
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getSizedIcon(const TFilePath &path,
                                    const TDimension &dim,
                                    const TFrameId &fid) {
  TDimension fileIconSize =
      (dim.lx > 0 && dim.ly > 0) ? dim : TDimension(80, 60);
  std::string id = FileIconRenderer::getId(path, fid, fileIconSize);

  QPixmap pix;
  if (::getIcon(id, pix, nullptr, fileIconSize)) {
    // A pending request and an evicted raster both have a key but no pixels.
    if (!pix.isNull() || m_pendingRequests.count(id)) return pix;
    removeIcon(id);
  }

  addTask(id, new FileIconRenderer(fileIconSize, path, fid));
  return QPixmap();
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::peekSizedIcon(const TFilePath &path,
                                     const TDimension &dim,
                                     const TFrameId &fid) {
  TDimension fileIconSize =
      (dim.lx > 0 && dim.ly > 0) ? dim : TDimension(80, 60);
  std::string id = FileIconRenderer::getId(path, fid, fileIconSize);
  QPixmap pix;
  ::getIcon(id, pix, nullptr, fileIconSize);
  return pix;
}

//-----------------------------------------------------------------------------

void IconGenerator::purgeResponsiveFileIconsExcept(
    const std::vector<TDimension> &keep) {
  std::set<std::string> keepSuffixes;
  for (const TDimension &d : keep)
    if (d.lx > 0 && d.ly > 0)
      keepSuffixes.insert("_r_" + std::to_string(d.lx) + "x" +
                          std::to_string(d.ly));

  // File icons share the "$:" prefix.
  std::vector<std::string> toRemove;
  const auto end = iconsMap.lower_bound("$;");
  for (auto it = iconsMap.lower_bound("$:"); it != end; ++it) {
    const std::string suf = sizedFileIconSuffix(*it);
    if (suf.empty() || keepSuffixes.count(suf)) continue;
    toRemove.push_back(*it);
  }
  for (const std::string &key : toRemove) removeIcon(key);
}

//-----------------------------------------------------------------------------

void IconGenerator::invalidate(const TFilePath &path, const TFrameId &fid) {
  std::string id = FileIconRenderer::getId(path, fid);
  removeIcon(id);
  removeSizedFileIcons(id);
  addTask(id, new FileIconRenderer(TDimension(80, 60), path, fid));
}

//-----------------------------------------------------------------------------

void IconGenerator::remove(const TFilePath &path, const TFrameId &fid) {
  std::string id = FileIconRenderer::getId(path, fid);
  removeIcon(id);
  removeSizedFileIcons(id);
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getXsheetFrameIcon(TXsheet *xsh, int row,
                                          const TDimension &dim,
                                          bool onDemand) {
  if (!xsh || row < 0 || dim.lx <= 0 || dim.ly <= 0) return QPixmap();

  std::string id = XsheetIconRenderer::xsheetFramePrefix(xsh) +
                   std::to_string(row) + "_" + std::to_string(dim.lx) + "x" +
                   std::to_string(dim.ly);

  QPixmap pix;
  if (::getIcon(id, pix) || onDemand) return pix;

  addTask(id, new XsheetIconRenderer(id, dim, xsh, row));
  return QPixmap();
}

//-----------------------------------------------------------------------------

void IconGenerator::removeXsheetFrameIcons(TXsheet *xsh) {
  if (!xsh) return;

  // iconsMap is sorted: the ids of the xsheet are contiguous
  const std::string prefix = XsheetIconRenderer::xsheetFramePrefix(xsh);
  std::vector<std::string> ids;
  for (IconIterator it = iconsMap.lower_bound(prefix);
       it != iconsMap.end() && it->compare(0, prefix.size(), prefix) == 0; ++it)
    ids.push_back(*it);
  for (const std::string &id : ids) removeIcon(id);
}

//-----------------------------------------------------------------------------

QPixmap IconGenerator::getSceneIcon(ToonzScene *scene) {
  std::string id(SceneIconRenderer::getId());

  QPixmap pix;
  if (::getIcon(id, pix)) return pix;

  // storeIcon(id, QPixmap());
  addTask(id, new SceneIconRenderer(getIconSize(), scene));

  return QPixmap();
}

//-----------------------------------------------------------------------------

void IconGenerator::invalidateSceneIcon() {
  removeIcon(SceneIconRenderer::getId());
}

//-----------------------------------------------------------------------------

void IconGenerator::remap(const std::string &newIconId,
                          const std::string &oldIconId) {
  IconIterator it = iconsMap.find(oldIconId);
  if (it == iconsMap.end()) return;

  iconsMap.erase(it);
  iconsMap.insert(newIconId);

  TImageCache::instance()->remap(newIconId, oldIconId);
}

//-----------------------------------------------------------------------------

void IconGenerator::clearRequests() { m_executor->cancelAll(); }

void IconGenerator::shutdown() {
  Q_ASSERT(QThread::currentThread() == thread());
  if (m_shutdownComplete) return;
  m_resumeNotification->stop();
  if (!m_shuttingDown) {
    // Close admission before cancellation can deliver any callbacks. Executor
    // retirement atomically cancels the queue and wakes persistent idle workers.
    m_shuttingDown = true;
    m_executor->beginRetirement();
  }
  drainExecutor();
  m_shutdownComplete = true;
}

void IconGenerator::drainExecutor() {
  while (!m_admittedRequests.empty() || !m_executor->isRetired()) {
    // QtOfflineGL surface creation uses a blocking GUI invocation. Waiting for
    // the worker without servicing these events would deadlock ordinary exit.
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 5);
    QThread::msleep(1);
  }
  // Worker QThreadStorage destructors queue offscreen-surface deletion to the
  // GUI. processEvents alone does not guarantee delivery of DeferredDelete.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

bool IconGenerator::pauseForSceneChange() {
  Q_ASSERT(QThread::currentThread() == thread());
  if (m_shuttingDown) return false;
  // A second call during the first drain must not report premature quiescence.
  if (m_sceneChangePaused) return false;
  try {
    // All allocation/configuration precedes cancellation and scene mutation.
    // Resume can swap this prepared executor without allocating or throwing.
    auto next = std::unique_ptr<TThread::Executor>(new TThread::Executor);
    next->setMaxActiveTasks(1);
    next->setDedicatedThreads(true);
    m_resumeExecutor = std::move(next);
    m_resumeNotification->stop();
    m_sceneChangePaused = true;
    m_executor->beginRetirement();
  } catch (...) {
    m_sceneChangePaused = false;
    m_resumeExecutor.reset();
    return false;
  }
  drainExecutor();
  if (m_shuttingDown) {
    resumeAfterSceneChange();
    return false;
  }
  return true;
}

void IconGenerator::resumeAfterSceneChange() noexcept {
  Q_ASSERT(QThread::currentThread() == thread());
  if (!m_sceneChangePaused) return;
  // Never reopen the executor if a caller attempts resume inside drain's
  // event service before the original pause has actually completed.
  if (!m_admittedRequests.empty() || !m_executor->isRetired()) return;
  if (!m_shuttingDown) m_executor.swap(m_resumeExecutor);
  m_resumeExecutor.reset();
  m_sceneChangePaused = false;
  // A terminal request made during a pause must never reopen admission.
  // Use the existing repaint notification, not a fabricated request completion.
  // Its prepared timer fires after the enclosing scene transition has returned.
  if (!m_shuttingDown) m_resumeNotification->start();
}

#ifdef BUILD_UI_PORT_TESTS
void IconGenerator::setTaskTestHook(TaskTestHook hook) {
  Q_ASSERT(QThread::currentThread() == thread());
  taskTestHook = std::move(hook);
}

std::vector<TThread::RunnableP> IconGenerator::lifecycleTestTasks() const {
  std::vector<TThread::RunnableP> tasks;
  for (const auto &entry : m_admittedRequests) tasks.push_back(entry.second);
  return tasks;
}
#endif

//-----------------------------------------------------------------------------

void IconGenerator::clearSceneIcons() {
  // Eliminate all icons whose prefix is not "$:" (that is, scene-independent
  // images).
  // The abovementioned prefix is internally recognized by the image cache when
  // the scene
  // changes to avoid clearing file browser's icons.

  // Observe that image cache's clear function invoked during scene changes is
  // called through
  // the ImageManager::clear() method, including FilmStrip icons.

  // note the ';' - which follows ':' in the ascii table
  iconsMap.erase(iconsMap.begin(), iconsMap.lower_bound("$:"));
  iconsMap.erase(iconsMap.lower_bound("$;"), iconsMap.end());
}

//-----------------------------------------------------------------------------

void IconGenerator::onStarted(TThread::RunnableP iconRenderer) {
  IconRenderer *ir = static_cast<IconRenderer *>(iconRenderer.getPointer());

  ir->hasStarted() = true;
}

//-----------------------------------------------------------------------------

void IconGenerator::onCanceled(TThread::RunnableP iconRenderer) {
  IconRenderer *ir = static_cast<IconRenderer *>(iconRenderer.getPointer());

  if (!ir->hasStarted()) {
    if (isCurrentRequest(iconRenderer)) removeIcon(ir->getId());
    finishRequest(iconRenderer, false);
  }
}

//-----------------------------------------------------------------------------

void IconGenerator::onFinished(TThread::RunnableP iconRenderer) {
  IconRenderer *ir = static_cast<IconRenderer *>(iconRenderer.getPointer());

  // Invalidating a frame may queue a replacement before this result arrives.
  // Only that latest generation may publish into the shared cache.
  if (m_shuttingDown || m_sceneChangePaused || !isCurrentRequest(iconRenderer) ||
      !iconsMap.count(ir->getId())) {
    if (isCurrentRequest(iconRenderer)) removeIcon(ir->getId());
    finishRequest(iconRenderer, false);
    return;
  }

  // if the icon was generated in TToonzImage format, cache it instead
  ToonzImageIconRenderer *tir = dynamic_cast<ToonzImageIconRenderer *>(ir);
  if (tir) {
    TRasterCM32P timgp = tir->getIcon_TnzImg();
    if (timgp) {
      ::setIcon_TnzImg(ir->getId(), timgp);
      finishRequest(iconRenderer, true);
      if (!m_shuttingDown && !m_sceneChangePaused) emit iconGenerated();
      return;
    }
  }

  // Update the icons map
  if (ir->getIcon()) {
    ::setIcon(ir->getId(), ir->getIcon());
    finishRequest(iconRenderer, true);
    if (!m_shuttingDown && !m_sceneChangePaused) emit iconGenerated();
  } else {
    removeIcon(ir->getId());
    finishRequest(iconRenderer, false);
  }
}

//-----------------------------------------------------------------------------

void IconGenerator::onException(TThread::RunnableP iconRenderer) {
  IconRenderer *ir = static_cast<IconRenderer *>(iconRenderer.getPointer());

  if (isCurrentRequest(iconRenderer)) removeIcon(ir->getId());
  finishRequest(iconRenderer, false);
}

//-----------------------------------------------------------------------------

void IconGenerator::onTerminated(TThread::RunnableP iconRenderer) {
  IconRenderer *ir = static_cast<IconRenderer *>(iconRenderer.getPointer());

  // A queued terminated signal may follow an already-delivered finish. Test
  // the actual completion predicate rather than entering an unconditional loop.
  while (!ir->completed()) {
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 5);
    QThread::msleep(1);
  }
}
