#include "toonzqt/dvdialog.h"
#include "levelsettingsundo.h"

#include "toonzqt/uitranslations.h"

// Tnz6 includes
#include "tapp.h"

// TnzQt includes
#include "toonzqt/icongenerator.h"

// TnzLib includes
#include "toonz/levelset.h"
#include "toonz/palettecontroller.h"
#include "toonz/toonzscene.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshpalettelevel.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshsoundlevel.h"

void LevelSettingsUndo::setName(const QString name) const {
  TLevelSet* levelSet =
      TApp::instance()->getCurrentScene()->getScene()->getLevelSet();
  levelSet->renameLevel(m_xl.getPointer(), name.toStdWString());
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  TApp::instance()->getCurrentScene()->notifyCastChange();
}

void LevelSettingsUndo::setPath(const TFilePath path) const {
  TXshSoundLevelP sdl = m_xl->getSoundLevel();
  if (sdl) {
    const TFilePath oldPath = sdl->getPath();
    sdl->setPath(path);
    try {
      sdl->loadSoundTrack();
    } catch (TException &e) {
      sdl->setPath(oldPath);
      DVGui::error(QString::fromStdWString(e.getMessage()));
      return;
    }
    TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
    TApp::instance()->getCurrentXsheet()->notifyXsheetSoundChanged();
    return;
  }

  TXshSimpleLevelP sl  = m_xl->getSimpleLevel();
  TXshPaletteLevelP pl = m_xl->getPaletteLevel();
  if (!sl && !pl) return;
  if (sl) {
    sl->setPath(path);
    TApp::instance()
        ->getPaletteController()
        ->getCurrentLevelPalette()
        ->setPalette(sl->getPalette());
    sl->invalidateFrames();
    std::vector<TFrameId> frames;
    sl->getFids(frames);
    for (auto const& fid : frames) {
      IconGenerator::instance()->invalidate(sl.getPointer(), fid);
    }
  } else if (pl) {
    pl->setPath(path);
    TApp::instance()
        ->getPaletteController()
        ->getCurrentLevelPalette()
        ->setPalette(pl->getPalette());
    pl->load();
  }
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

void LevelSettingsUndo::setScanPath(const TFilePath path) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() != TZP_XSHLEVEL) return;
  sl->setScannedPath(path);
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
}

void LevelSettingsUndo::setDpiType(LevelProperties::DpiPolicy policy) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() == PLI_XSHLEVEL) return;
  sl->getProperties()->setDpiPolicy(policy);
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setDpi(TPointD dpi) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() == PLI_XSHLEVEL) return;
  sl->getProperties()->setDpi(dpi);
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setSubsampling(int subsampling) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() == PLI_XSHLEVEL) return;
  sl->getProperties()->setSubsampling(subsampling);
  sl->invalidateFrames();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
  TApp::instance()
      ->getCurrentXsheet()
      ->getXsheet()
      ->getStageObjectTree()
      ->invalidateAll();
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setDoPremulti(bool on) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() == PLI_XSHLEVEL) return;
  sl->getProperties()->setDoPremultiply(on);
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setSoftness(int softness) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() == PLI_XSHLEVEL) return;
  sl->getProperties()->setDoAntialias(softness);
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setWhiteTransp(bool on) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() == PLI_XSHLEVEL) return;
  sl->getProperties()->setWhiteTransp(on);
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setColorSpaceGamma(double gamma) const {
  TXshSimpleLevelP sl = m_xl->getSimpleLevel();
  if (!sl || sl->getType() != OVL_XSHLEVEL) return;
  sl->getProperties()->setColorSpaceGamma(gamma);
  sl->invalidateFrames();
  TApp::instance()->getCurrentScene()->setDirtyFlag(true);
  TApp::instance()
      ->getCurrentXsheet()
      ->getXsheet()
      ->getStageObjectTree()
      ->invalidateAll();
  TApp::instance()->getCurrentLevel()->notifyLevelChange();
}

void LevelSettingsUndo::setValue(const QVariant value) const {
  switch (m_type) {
  case Name:
    setName(value.toString());
    break;
  case Path:
    setPath(TFilePath(value.toString()));
    break;
  case ScanPath:
    setScanPath(TFilePath(value.toString()));
    break;
  case DpiType:
    setDpiType(LevelProperties::DpiPolicy(value.toInt()));
    break;
  case Dpi: {
    QPointF dpi = value.toPointF();
    setDpi(TPointD(dpi.x(), dpi.y()));
    break;
  }
  case Subsampling:
    setSubsampling(value.toInt());
    break;
  case DoPremulti:
    setDoPremulti(value.toBool());
    break;
  case Softness:
    setSoftness(value.toInt());
    break;
  case WhiteTransp:
    setWhiteTransp(value.toBool());
    break;
  case ColorSpaceGamma:
    setColorSpaceGamma(value.toDouble());
    break;
  default:
    break;
  }
  // This signal is for updating the level settings
  TApp::instance()->getCurrentScene()->notifySceneChanged();
}

QString LevelSettingsUndo::getHistoryString() {
  return UiTranslations::text(QObject::tr("Edit Level Settings : %1"))
      .arg(QString::fromStdWString(m_xl->getName()));
}
