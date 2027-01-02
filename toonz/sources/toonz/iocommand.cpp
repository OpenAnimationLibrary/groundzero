#include "toonzqt/uitranslations.h"
#include <memory>
#include <cwctype>
#include <limits>
#include <exception>

#include "iocommand.h"
#include "transitionchoices.h"
#include "activechecks.h"
#include "importpdf.h"

#include "vectoractionmenu.h"

#include "amactionmenu.h"
#include "amchoreography.h"
#include "amproject.h"
#include "vectoractionmenu.h"

// Toonz includes
#include "menubarcommandids.h"
#include "filebrowserpopup.h"
#include "tapp.h"
#include "history.h"
#include "fileselection.h"
#include "previewer.h"
#include "previewfxmanager.h"
#include "tcontenthistory.h"
#include "filebrowsermodel.h"
#include "mainwindow.h"
#include "overwritepopup.h"
#include "cleanupsettingspopup.h"
#include "psdsettingspopup.h"
#include "filebrowser.h"
#include "versioncontrol.h"
#include "cachefxcommand.h"
#include "xdtsio.h"
#include "sxfio.h"
#include "expressionreferencemanager.h"
#include "levelcommand.h"
#include "columncommand.h"
#include "tstreamexception.h"
#include "historytypes.h"

// TnzTools includes
#include "tools/toolhandle.h"
#include "tools/toolcommandids.h"

// ToonzQt includes
#include "toonzqt/gutil.h"
#include "toonzqt/icongenerator.h"
#include "toonzqt/swatchviewer.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/dvdialog.h"
#include "toonzqt/imageutils.h"

// ToonzLib includes
#include "toonz/preferences.h"
#include "toonz/palettecontroller.h"
#include "toonz/tscenehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/tpalettehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshglblevel.h"
#include "toonz/txshexrlevel.h"
#include "toonz/svglevelloader.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/sceneproperties.h"
#include "librarycommand.h"
#include "toonz/levelproperties.h"
#include "toonz/stage2.h"
#include "toonz/imagemanager.h"
#include "toonz/sceneresources.h"
#include "toonz/txshsoundlevel.h"
#include "toonz/txshpalettecolumn.h"
#include "toonz/txshpalettelevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsoundtextcolumn.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/tstageobject.h"
#include "toonz/txshcolumn.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/levelset.h"
#include "toonz/namebuilder.h"
#include "toonz/fullcolorpalette.h"
#include "toonz/palettecmd.h"
#include "toonz/toonzimageutils.h"
#include "toonz/imagestyles.h"
#include "toutputproperties.h"
#include "trasterfx.h"
#include "toonz/studiopalette.h"
#include "convert2tlv.h"

// Dedicated EXR level support.  This header intentionally stays private to
// toonzlib until the retained-source API settles.
#include "../toonzlib/exrlevelloader.h"

// TnzCore includes
#include "tofflinegl.h"
#include "tvectorimage.h"
#include "timage_io.h"
#include "tvectorrenderdata.h"
#include "tropcm.h"
#include "tfiletype.h"
#include "tdoubleparam.h"
#include "tunit.h"
#include "tproperty.h"
#include "tlevel.h"
#include "tlevel_io.h"

// Qt includes
#include <QLabel>
#include <QMessageBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QVBoxLayout>
#include <QPushButton>
#include <QApplication>
#include <QByteArray>
#include <QClipboard>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QCryptographicHash>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QProgressDialog>

// boost includes
#include <boost/optional.hpp>
#include <boost/utility/in_place_factory.hpp>

// #define USE_SQLITE_HDPOOL

using namespace DVGui;
using namespace ImageUtils;

//-----------------------------------------------------------------------------
namespace {
//-----------------------------------------------------------------------------

TXshLevel *getLevelByPath(ToonzScene *scene, const TFilePath &actualPath);

// forward declaration
class RenderingSuspender;

class SaveInProgressGuard {
  bool m_acquired;

public:
  SaveInProgressGuard()
      : m_acquired(!TApp::instance()->isSaveInProgress()) {
    if (m_acquired) TApp::instance()->setSaveInProgress(true);
  }

  ~SaveInProgressGuard() {
    if (m_acquired) TApp::instance()->setSaveInProgress(false);
  }

  bool acquired() const { return m_acquired; }
};

//===========================================================================
// class ResourceImportDialog
//---------------------------------------------------------------------------

class ResourceImportDialog final : public ResourceImportStrategy {
  OverwriteDialog *m_dialog;
  bool m_isLastResource;
  bool m_importQuestionAsked;
  bool m_aborted;
  TFilePath m_dstFolder;
  bool m_importEnabled;
  std::map<TFilePath, TFilePath> m_importedFiles;

public:
  enum Resolution { A_IMPORT, A_LOAD, A_CANCEL };

public:
  ResourceImportDialog()
      : ResourceImportStrategy(ResourceImportStrategy::IMPORT_AND_RENAME)
      , m_dialog(0)
      , m_isLastResource(false)
      , m_importQuestionAsked(false)
      , m_aborted(false)
      , m_importEnabled(false) {
    m_dialog = new OverwriteDialog;
  }

  ~ResourceImportDialog() {
    if (m_dialog) m_dialog->deleteLater();
  }

  bool isImportEnabled() const { return m_importEnabled; }
  bool importsFxResources() const override { return m_importEnabled; }
  void setImportEnabled(bool enabled) {
    m_importQuestionAsked = true, m_importEnabled = enabled;
  }

  void setDstFolder(const TFilePath &dstFolder) { m_dstFolder = dstFolder; }
  TFilePath getDstFolder() const { return m_dstFolder; }

  int askImportQuestion(const TFilePath &path) {
    if (m_importQuestionAsked)
      return isImportEnabled() ? A_IMPORT : A_LOAD;
    else {
      m_importQuestionAsked = true;

      QString label =
          UiTranslations::text(QObject::tr(
              "File %1 doesn't belong to the current project.\n"
              "Do you want to import it or load it from its original location?"))
              .arg(QString::fromStdWString(path.getWideString()));
      QString checkBoxLabel =
          UiTranslations::text(QObject::tr("Always do this action."))
              .arg(QString::fromStdWString(path.getWideString()));
      QString addSeparatorLabel = QObject::tr("Add separator for Frames");
      QStringList buttons;
      buttons << QObject::tr("Import") << QObject::tr("Load")
              << QObject::tr("Cancel");
      DVGui::MessageAndCheckboxDialog *importDialog =
          DVGui::createMsgandCheckbox(DVGui::QUESTION, label, checkBoxLabel,
                                      buttons, 0, Qt::Unchecked);
      int ret     = importDialog->exec();
      int checked = importDialog->getChecked();
      importDialog->deleteLater();

      if (ret == 0 || ret == 3) {
        m_aborted = true;
        return A_CANCEL;
      }
      if (ret == 1 && checked > 0) {
        Preferences::instance()->setValue(importPolicy, 1);
        TApp::instance()->getCurrentScene()->notifyImportPolicyChanged(1);
      } else if (ret == 2 && checked > 0) {
        Preferences::instance()->setValue(importPolicy, 2);
        TApp::instance()->getCurrentScene()->notifyImportPolicyChanged(2);
      }
      m_importEnabled = (ret == 1);
      return ret == 1 ? A_IMPORT : A_LOAD;
    }
  }

  void setIsLastResource(bool isLastResource) {
    m_isLastResource = isLastResource;
  }

  bool aborted() const { return m_aborted || m_dialog->cancelPressed(); }

  //
  // process the file 'srcPath' (possibly copying it)
  // scrPath can be a coded path (related to srcScene); srcScene can be 0
  // the method returns the processed codedPath (related to scene)
  //
  TFilePath process(ToonzScene *scene, ToonzScene *srcScene,
                    TFilePath srcPath) override {
    TFilePath actualSrcPath = srcPath;
    if (srcScene) actualSrcPath = srcScene->decodeFilePath(srcPath);

    if (!isImportEnabled()) {
      TFilePath path = scene->codeFilePath(actualSrcPath);
      return path;
    }
    if ((!scene->isExternPath(actualSrcPath) && m_dstFolder.isEmpty()) ||
        m_dialog->cancelPressed())
      return srcPath;

    // find the proper dstPath (coded)
    TFilePath dstPath;
    if (srcPath.getWideString().find(L'+') == 0) {
      dstPath = srcPath;
      // override the folder
      if (m_dstFolder != TFilePath()) {
        // +drawings/oldfolder/level.pli =>
        // +drawings/xsheetfolder/oldfolder/level.pli
        std::wstring head;
        TFilePath tail;
        dstPath.split(head, tail);
        dstPath = TFilePath(head) + m_dstFolder + tail;
      }
    } else {
      dstPath = scene->getImportedLevelPath(srcPath);
      // override the folder
      if (m_dstFolder != TFilePath())
        dstPath = dstPath.withParentDir(dstPath.getParentDir() + m_dstFolder);
    }

    // actual path
    TFilePath actualDstPath = scene->decodeFilePath(dstPath);
    assert(actualDstPath != TFilePath());

    std::map<TFilePath, TFilePath>::iterator it =
        m_importedFiles.find(actualDstPath);
    if (it != m_importedFiles.end()) return it->second;
    m_importedFiles[actualDstPath] = dstPath;

    // possibly, a level already exists
    bool overwritten = false;
    if (TSystem::doesExistFileOrLevel(actualDstPath)) {
      std::wstring newName =
          m_dialog->execute(scene, dstPath, m_isLastResource == false);
      if (m_dialog->cancelPressed()) return srcPath;
      int importMode = m_dialog->getChoice();
      if (importMode == OverwriteDialog::KEEP_OLD)
        return dstPath;
      else if (importMode == OverwriteDialog::OVERWRITE)
        overwritten = true;
      else {
        dstPath                        = dstPath.withName(newName);
        m_importedFiles[actualDstPath] = dstPath;
        actualDstPath                  = actualDstPath.withName(newName);
      }
    }

    // copy resources
    try {
      if (TSystem::doesExistFileOrLevel(actualDstPath))
        TSystem::removeFileOrLevel(actualDstPath);
      if (TSystem::doesExistFileOrLevel(actualSrcPath))
        TXshSimpleLevel::copyFiles(actualDstPath, actualSrcPath);
    } catch (TException &e) {
      DVGui::Dialog *errorDialog = DVGui::createMsgBox(
          DVGui::WARNING,
          "Can't copy resources: " + QString::fromStdWString(e.getMessage()),
          QStringList("OK"), 0);

      errorDialog->exec();
      errorDialog->deleteLater();
    }
    // notify
    FileBrowser::refreshFolder(actualDstPath.getParentDir());
    IconGenerator::instance()->invalidate(actualDstPath);

    // refresh icons and level path
    if (overwritten) {
      class LoadingRangeRestorer final {
        TFrameId m_from, m_to;

      public:
        LoadingRangeRestorer(TFrameId from, TFrameId to)
            : m_from(from), m_to(to) {}
        ~LoadingRangeRestorer() { setLoadingLevelRange(m_from, m_to); }
      };

      std::vector<TXshSimpleLevel *> levelsToRefresh;
      TLevelSet *levelSet       = scene->getLevelSet();
      const bool isExrOverwrite = actualDstPath.getType() == "exr";
      std::unique_ptr<LoadingRangeRestorer> loadingRangeRestorer;
      if (isExrOverwrite) {
        TFrameId loadingRangeFrom, loadingRangeTo;
        getLoadingLevelRange(loadingRangeFrom, loadingRangeTo);
        loadingRangeRestorer = std::make_unique<LoadingRangeRestorer>(
            loadingRangeFrom, loadingRangeTo);

        // Refresh every already-loaded EXR binding in full. Preserve the
        // one-shot range for the requested import that follows this resource
        // operation. Other formats retain their legacy consume-on-refresh
        // behavior.
        setLoadingLevelRange(TFrameId(1), TFrameId(0));

        for (int i = 0; i < levelSet->getLevelCount(); ++i) {
          TXshLevel *level = levelSet->getLevel(i);
          TXshSimpleLevel *simpleLevel =
              level ? level->getSimpleLevel() : nullptr;
          if (simpleLevel &&
              scene->decodeFilePath(simpleLevel->getPath()) == actualDstPath)
            levelsToRefresh.push_back(simpleLevel);
        }
      }

      // A multipart EXR document may back several retained sibling levels.
      // Refresh all of them after overwrite so no AOV keeps an old builder or
      // cached image. Other formats retain the established path-only lookup.
      if (levelsToRefresh.empty()) {
        TXshLevel *level = getLevelByPath(scene, actualDstPath);
        if (level && level->getSimpleLevel())
          levelsToRefresh.push_back(level->getSimpleLevel());
      }

      for (TXshSimpleLevel *sl : levelsToRefresh) {
        std::vector<TFrameId> fids;
        sl->getFids(fids);
        sl->setPath(sl->getPath(), false);
        for (const TFrameId &fid : fids)
          IconGenerator::instance()->invalidate(sl, fid);
      }
    }
    return dstPath;
  }
};

//===========================================================================
// getLevelByPath(scene, actualPath)
//---------------------------------------------------------------------------

TXshLevel *getLevelByPath(ToonzScene *scene, const TFilePath &actualPath) {
  TLevelSet *levelSet = scene->getLevelSet();
  for (int i = 0; i < levelSet->getLevelCount(); i++) {
    TXshLevel *xl = levelSet->getLevel(i);
    if (!xl) continue;
    // Multiple EXR levels may intentionally share one physical document.
    // Path-only callers mean the document's primary image; selected sibling
    // images are found through ExrLevel::findRetainedLevel instead.
    if (TXshExrLevel *exrLevel =
            dynamic_cast<TXshExrLevel *>(xl->getSimpleLevel()))
      if (!exrLevel->isDefaultSelection()) continue;
    TFilePath fp = scene->decodeFilePath(xl->getPath());
    if (fp == actualPath) return xl;
  }
  return 0;
}

//===========================================================================
// getSimpleLevelByPath(scene, actualPath)
//---------------------------------------------------------------------------

TXshSimpleLevel *getSimpleLevelByPath(ToonzScene *scene,
                                      const TFilePath &actualPath) {
  TXshLevel *xl = getLevelByPath(scene, actualPath);
  if (!xl) return 0;
  TXshSimpleLevel *sl = xl->getSimpleLevel();
  return sl;
}

//===========================================================================
// beforeCellsInsert(xsh, row, col, rowCount)
//---------------------------------------------------------------------------

bool beforeCellsInsert(TXsheet *xsh, int row, int &col, int rowCount,
                       int newLevelColumnType) {
  bool shiftColumn   = false;
  int i              = 0;
  TXshColumn *column = xsh->getColumn(col);

  for (i = 0; i < rowCount && xsh->getCell(row + i, col).isEmpty(); i++) {
  }
  int type = (column && !column->isEmpty()) ? column->getColumnType()
                                            : newLevelColumnType;
  // If some used cells in range or column type mismatch must insert a column.
  if (col < 0 || i < rowCount || newLevelColumnType != type) {
    col += 1;
    TApp::instance()->getCurrentColumn()->setColumnIndex(col);
    shiftColumn = true;
    xsh->insertColumn(col);
  } else {
    // don't overlap
    xsh->removeCells(row, col, rowCount);
  }
  return shiftColumn;
}

//===========================================================================
// removeColumnsCreatedPast(xsh, columnCountBefore)
//
// Exposing cells in a column past the last one creates that column and the
// empty ones before it. Undo clears the cells; this removes the trailing empty
// columns the command created so the sheet is as it was.
//---------------------------------------------------------------------------

void removeColumnsCreatedPast(TXsheet *xsh, int columnCountBefore) {
  while (xsh->getColumnCount() > columnCountBefore) {
    TXshColumn *last = xsh->getColumn(xsh->getColumnCount() - 1);
    if (last && !last->isEmpty()) return;
    xsh->removeColumn(xsh->getColumnCount() - 1);
  }
}

//===========================================================================
// getLevelType(actualLevelPath)
//---------------------------------------------------------------------------

int getLevelType(const TFilePath &actualPath) {
  TFileType::Type type = TFileType::getInfo(actualPath);
  if (type == TFileType::RASTER_IMAGE || type == TFileType::RASTER_LEVEL ||
      type == TFileType::CMAPPED_LEVEL) {
    std::string ext = actualPath.getType();
    if (ext == "tzp" || ext == "tzu" || ext == "tzl" || ext == "tlv")
      return TZP_XSHLEVEL;
    else
      return OVL_XSHLEVEL;
  } else if (type == TFileType::VECTOR_LEVEL) {
    return PLI_XSHLEVEL;
  } else
    return UNKNOWN_XSHLEVEL;
}

//===========================================================================
// removeSameNamedUnusedLevel(scene, actualPath, levelName);
//---------------------------------------------------------------------------

void removeSameNamedUnusedLevel(ToonzScene *scene, const TFilePath actualPath,
                                std::wstring levelName,
                                TXshLevel *replacement = nullptr) {
  if (QString::fromStdWString(levelName).isEmpty()) {
    // if the option is set in the preferences,
    // remove the scene numbers("c####_") from the file name
    levelName = scene->getLevelNameWithoutSceneNumber(actualPath.getWideName());
  }

  TLevelSet *levelSet = scene->getLevelSet();
  NameModifier nm(levelName);
  levelName = nm.getNext();
  while (1) {
    TXshLevel *existingLevel = levelSet->getLevel(levelName);
    // if the level name is not used in the cast, nothing to do
    if (!existingLevel || existingLevel == replacement) return;
    // try if the existing level is unused in the xsheet and remove from the
    // cast
    else if (LevelCmd::removeLevelFromCast(existingLevel, scene, false)) {
      if (replacement) levelSet->renameLevel(replacement, levelName);
      DVGui::info(UiTranslations::text(QObject::tr("Removed unused level %1 from the scene cast. "
                              "(This behavior can be disabled in Preferences.)"))
                      .arg(QString::fromStdWString(levelName)));
      return;
    }
    levelName = nm.getNext();
  }
}

//===========================================================================
// class LoadLevelUndo
//---------------------------------------------------------------------------

void placeModel(TXsheet *xsheet, int column,
                const std::array<double, 3> &position) {
  auto *object = xsheet->getStageObject(TStageObjectId::ColumnId(column));
  object->getParam(TStageObject::T_X)->setDefaultValue(position[0]);
  object->getParam(TStageObject::T_Y)->setDefaultValue(position[1]);
  object->getParam(TStageObject::T_Z)->setDefaultValue(position[2]);
}

void placeChoreographyModel(TXsheet *xsheet, int column,
                            const otam::ChoreographyInstance &instance) {
  auto *object = xsheet->getStageObject(TStageObjectId::ColumnId(column));
  object->setName(instance.name);
  // Native model geometry uses centimeters. Stage XY channels use inches;
  // Z uses stage units (72 per inch), matching amModelPlacement().
  object->getParam(TStageObject::T_X)
      ->setDefaultValue(instance.position[0] / 2.54);
  object->getParam(TStageObject::T_Y)
      ->setDefaultValue(instance.position[1] / 2.54);
  object->getParam(TStageObject::T_Z)
      ->setDefaultValue(instance.position[2] * Stage::inch / 2.54);
  object->getParam(TStageObject::T_RotationX)
      ->setDefaultValue(instance.rotation[0]);
  object->getParam(TStageObject::T_RotationY)
      ->setDefaultValue(instance.rotation[1]);
  object->getParam(TStageObject::T_Angle)
      ->setDefaultValue(instance.rotation[2]);
  object->getParam(TStageObject::T_ScaleX)->setDefaultValue(instance.scale[0]);
  object->getParam(TStageObject::T_ScaleY)->setDefaultValue(instance.scale[1]);
  object->getParam(TStageObject::T_ScaleZ)->setDefaultValue(instance.scale[2]);
}

struct ProjectPlacement {
  std::shared_ptr<const otam::BoneAnimation> animation;
  bool visible = true;
  void apply(TXsheet *sheet, int index, TXshLevelP level) const {
    auto *column = sheet->getColumn(index);
    if (!column || !column->getLevelColumn()) return;
    column->setCamstandVisible(visible);
    column->setPreviewVisible(visible);
    if (animation) column->getLevelColumn()->setAMBones({level, animation});
  }
};

class LoadLevelUndo final : public TUndo {
  std::optional<ProjectPlacement> m_project;
  std::optional<std::array<double, 3>> m_modelPosition;
  std::optional<otam::ChoreographyInstance> m_choreographyInstance;
  TXshLevelP m_level;
  TFilePath m_levelSetFolder;
  int m_row, m_col, m_rowCount;
  bool m_columnInserted;
  int m_columnCountBefore;
  std::vector<TXshCell> m_cells;
  bool m_isFirstTime;

public:
  LoadLevelUndo()
      : m_level()
      , m_levelSetFolder()
      , m_row(0)
      , m_col(0)
      , m_rowCount(0)
      , m_columnInserted(false)
      , m_columnCountBefore((std::numeric_limits<int>::max)())
      , m_isFirstTime(true) {}
  void setLevel(TXshLevel *xl) { m_level = xl; }
  void setLevelSetFolder(const TFilePath &levelSetFolder) {
    m_levelSetFolder = levelSetFolder;
  }
  void setIsFirstTime(bool flag) { m_isFirstTime = flag; }
  void setModelPosition(const std::array<double, 3> &position) {
    m_modelPosition = position;
  }
  void setProjectPlacement(const ProjectPlacement &p) { m_project = p; }
  void setChoreographyInstance(const otam::ChoreographyInstance &instance) {
    m_choreographyInstance = instance;
  }
  void setCells(TXsheet *xsh, int row, int col, int rowCount) {
    m_row      = row;
    m_col      = col;
    m_rowCount = rowCount;
    if (rowCount > 0) {
      m_cells.resize(rowCount);
      xsh->getCells(row, col, rowCount, &m_cells[0]);
    } else
      m_cells.clear();
  }
  void setColumnInserted(bool columnInserted) {
    m_columnInserted = columnInserted;
  }
  void setColumnCountBefore(int count) { m_columnCountBefore = count; }

  void undo() const override {
    TApp *app = TApp::instance();
    /*- 最初にシーンに読み込んだ操作のUndoのとき、Castから除く -*/
    if (m_level && m_isFirstTime)
      app->getCurrentScene()->getScene()->getLevelSet()->removeLevel(
          m_level.getPointer());
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    if (m_columnInserted)
      xsh->removeColumn(m_col);
    else {
      xsh->removeCells(m_row, m_col, m_rowCount);
      xsh->insertCells(m_row, m_col, m_rowCount);  // insert empty cells
      // Remove sound or palette column if it is empty.
      if (xsh->getColumn(m_col) && xsh->getColumn(m_col)->isEmpty()) {
        TXshColumn::ColumnType columnType =
            xsh->getColumn(m_col)->getColumnType();
        if (columnType != TXshColumn::eLevelType) {
          TStageObjectTree *stageObjectTree = xsh->getStageObjectTree();
          int lastIndex = stageObjectTree->getStageObjectCount();
          stageObjectTree->getStageObject(TStageObjectId::ColumnId(lastIndex),
                                          true);
          stageObjectTree->swapColumns(m_col, lastIndex);
          xsh->removeColumn(m_col);
          xsh->insertColumn(m_col);
          stageObjectTree->swapColumns(lastIndex, m_col);
        }
      }
    }
    removeColumnsCreatedPast(xsh, m_columnCountBefore);
    app->getCurrentXsheet()->notifyXsheetChanged();
    if (app->getCurrentFrame()->isEditingLevel() &&
        app->getCurrentLevel()->getLevel() == m_level.getPointer())
      app->getCurrentLevel()->setLevel(0);
    app->getCurrentScene()->notifyCastChange();
  }
  void redo() const override {
    TApp *app = TApp::instance();
    if (m_level)
      app->getCurrentScene()->getScene()->getLevelSet()->insertLevel(
          m_level.getPointer());
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    if (m_columnInserted) xsh->insertColumn(m_col);
    if (m_rowCount > 0) {
      xsh->removeCells(m_row, m_col, m_rowCount);
      xsh->insertCells(m_row, m_col, m_rowCount);
      xsh->setCells(m_row, m_col, m_rowCount, &m_cells[0]);
    }
    if (m_modelPosition) placeModel(xsh, m_col, *m_modelPosition);
    if (m_project) m_project->apply(xsh, m_col, m_level);
    if (m_choreographyInstance)
      placeChoreographyModel(xsh, m_col, *m_choreographyInstance);
    app->getCurrentXsheet()->notifyXsheetChanged();
    if (app->getCurrentFrame()->isEditingLevel() &&
        app->getCurrentLevel()->getLevel() == 0)
      app->getCurrentLevel()->setLevel(m_level.getPointer());
    app->getCurrentScene()->notifyCastChange();
  }
  int getSize() const override {
    return sizeof(*this) + sizeof(TXshCell) * m_cells.size() +
           sizeof(TXshLevel);
  }
  QString getHistoryString() override {
    return (m_modelPosition ? QObject::tr("Place Model %1")
                            : QObject::tr("Load Level  %1"))
        .arg(QString::fromStdWString(m_level->getName()));
  }
};

//===========================================================================
// class LoadLevelAndReplaceUndo
//---------------------------------------------------------------------------

class LoadAndReplaceLevelUndo final : public TUndo {
  TXshSimpleLevelP m_level;
  QMap<QPair<int, int>, QPair<TXshSimpleLevelP, TFrameId>> m_oldLevels;
  int m_row0, m_col0, m_row1, m_col1;

public:
  LoadAndReplaceLevelUndo(const TXshSimpleLevelP &level, int row0, int col0,
                          int row1, int col1)
      : m_level(level), m_row0(row0), m_row1(row1), m_col0(col0), m_col1(col1) {
    int c, r;
    TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();
    for (c = m_col0; c <= m_col1; c++)
      for (r = m_row0; r <= m_row1; r++) {
        TXshSimpleLevel *oldLevel = xsh->getCell(r, c).getSimpleLevel();
        TFrameId fid              = xsh->getCell(r, c).getFrameId();
        QPair<int, int> cellId(r, c);
        m_oldLevels[cellId] = QPair<TXshSimpleLevelP, TFrameId>(oldLevel, fid);
      }
  }

  void undo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    int c, r;
    for (c = m_col0; c <= m_col1; c++)
      for (r = m_row0; r <= m_row1; r++) {
        QPair<int, int> cellId(r, c);
        TXshSimpleLevel *oldLevel = m_oldLevels[cellId].first.getPointer();
        TFrameId fid              = m_oldLevels[cellId].second;
        TXshCell cell             = xsh->getCell(r, c);
        cell.m_level              = oldLevel;
        cell.m_frameId            = fid;
        xsh->setCell(r, c, cell);
      }
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->notifyCastChange();
  }

  void redo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    int c, r;
    for (c = m_col0; c <= m_col1; c++)
      for (r = m_row0; r <= m_row1; r++) {
        QPair<int, int> cellId(r, c);
        TFrameId fid   = m_oldLevels[cellId].second;
        TXshCell cell  = xsh->getCell(r, c);
        cell.m_level   = m_level.getPointer();
        cell.m_frameId = fid;
        xsh->setCell(r, c, cell);
      }
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->notifyCastChange();
  }

  int getSize() const override { return sizeof(*this); }
  QString getHistoryString() override {
    return UiTranslations::text(QObject::tr("Load and Replace Level  %1"))
        .arg(QString::fromStdWString(m_level->getName()));
  }
};

//===========================================================================
// loadPalette(scene, actualPath, row, col)
//---------------------------------------------------------------------------

TXshLevel *loadPalette(ToonzScene *scene, TFilePath actualPath,
                       TFilePath castFolder, int row, int &col) {
  TFilePath palettePath     = actualPath;
  TXsheet *xsh              = scene->getXsheet();
  TXshPaletteColumn *column = new TXshPaletteColumn;
  xsh->insertColumn(col, column);
  TXshLevel *level =
      scene->createNewLevel(PLT_XSHLEVEL, palettePath.getWideName());
  level->getPaletteLevel()->setPath(scene->codeFilePath(palettePath));
  level->getPaletteLevel()->load();
  TXshCell cell;
  cell.m_level   = level;
  cell.m_frameId = TFrameId(1);
  xsh->setCell(row, col, cell);
  xsh->updateFrameCount();
  // Undo
  LoadLevelUndo *undo = new LoadLevelUndo();
  undo->setLevel(level);
  undo->setLevelSetFolder(castFolder);
  undo->setCells(scene->getXsheet(), row, col, 1);
  undo->setColumnInserted(true);
  TUndoManager::manager()->add(undo);
  return level;
}

//===========================================================================
// substituteLevel() ; TODO: move to a different file
//---------------------------------------------------------------------------

void substituteLevel(TXsheet *xsh, TXshLevel *srcLevel, TXshLevel *dstLevel) {
  std::set<TXshChildLevel *> substitutedSubs;

  for (int c = 0; c < xsh->getColumnCount(); c++) {
    int r0 = 0, r1 = -1;
    xsh->getCellRange(c, r0, r1);
    if (r0 > r1) continue;
    int rowCount = r1 - r0 + 1;
    std::vector<TXshCell> cells(rowCount);
    xsh->getCells(r0, c, rowCount, &cells[0]);
    bool changed = false;
    for (int i = 0; i < rowCount; i++) {
      if (!cells[i].isEmpty()) {
        if (cells[i].m_level.getPointer() == srcLevel) {
          cells[i].m_level = dstLevel;
          changed          = true;
        } else {
          // Recursive on sub-xsheets
          TXshChildLevel *childLevel = cells[i].m_level->getChildLevel();
          if (childLevel)
            if (substitutedSubs.find(childLevel) == substitutedSubs.end()) {
              substituteLevel(childLevel->getXsheet(), srcLevel, dstLevel);
              substitutedSubs.insert(childLevel);
            }
        }
      }
    }
    if (changed) xsh->setCells(r0, c, rowCount, &cells[0]);
  }
}

//===========================================================================
// class ChildLevelResourceImporter
//---------------------------------------------------------------------------

class ChildLevelResourceImporter final : public ResourceProcessor {
  ToonzScene *m_parentScene;
  ToonzScene *m_childScene;

  ResourceImportStrategy &m_importStrategy;
  TFilePath m_levelSetFolder;
  TXshLevel::LibraryProvenance m_libraryOrigin;

  void recordSource(TXshLevel *level, const TFilePath &original, const TFilePath &destination) {
    level->renewCastId();  // Loading a scene as a sub-xsheet creates distinct Cast entries.
    auto provenance = m_libraryOrigin;
    if (provenance.relationship != TXshLevel::LibraryProvenance::NotRecorded) {
      provenance.sourceAssetPath = original.getQString();
      provenance.relationship = original == m_parentScene->decodeFilePath(destination)
                                    ? TXshLevel::LibraryProvenance::Linked
                                    : TXshLevel::LibraryProvenance::LocalCopy;
      level->setLibraryProvenance(provenance);
    } else if (original != m_parentScene->decodeFilePath(destination)) {
      level->detachLibrarySource(TXshLevel::LibraryProvenance::LocalCopy);
    }
  }

  template <class Level>
  void importModel(Level *level);

public:
  ChildLevelResourceImporter(ToonzScene *parentScene, ToonzScene *childScene,
                             ResourceImportStrategy &importStrategy);

  void setLevelSetFolder(const TFilePath &levelSetFolder) {
    m_levelSetFolder = levelSetFolder;
  }
  void setLibraryOrigin(const TXshLevel::LibraryProvenance &origin) { m_libraryOrigin = origin; }

  void process(TXshSimpleLevel *sl) override;
  void process(TXshPaletteLevel *sl) override;
  void process(TXshSoundLevel *sl) override;
  void process(TXshAMLevel *sl) override;
  void process(TXshGlbLevel *sl) override;
  bool aborted() const override { return m_importStrategy.aborted(); }
};

//---------------------------------------------------------------------------

ChildLevelResourceImporter::ChildLevelResourceImporter(
    ToonzScene *parentScene, ToonzScene *childScene,
    ResourceImportStrategy &importStrategy)
    : m_parentScene(parentScene)
    , m_childScene(childScene)
    , m_importStrategy(importStrategy)
    , m_levelSetFolder() {}

//---------------------------------------------------------------------------

void ChildLevelResourceImporter::process(TXshSimpleLevel *sl) {
  TLevelSet *parentLevelSet = m_parentScene->getLevelSet();
  if (!m_importStrategy.importsFxResources() && parentLevelSet->hasLevel(sl->getName())) {
    TXshSimpleLevel *other =
        parentLevelSet->getLevel(sl->getName())->getSimpleLevel();
    if (other)  // in case that the retrieved level from scene cast is
                // subXSheetLevel
    {
      TFilePath otherActualPath =
          m_parentScene->decodeFilePath(other->getPath());
      TFilePath slActualPath = m_childScene->decodeFilePath(sl->getPath());
      const auto *sourceExr  = dynamic_cast<const TXshExrLevel *>(sl);
      const auto *otherExr   = dynamic_cast<const TXshExrLevel *>(other);
      const bool sameExrBinding =
          (!sourceExr && !otherExr) ||
          (sourceExr && otherExr && sourceExr->isDeep() == otherExr->isDeep() &&
           sourceExr->getSelection() == otherExr->getSelection() &&
           sourceExr->isPrimaryBinding() == otherExr->isPrimaryBinding());
      if (otherActualPath == slActualPath && sameExrBinding &&
          other->getProperties()->options() == sl->getProperties()->options()) {
        substituteLevel(m_childScene->getXsheet(), sl, other);
        return;
      }
    }
  }

  const TFilePath original = m_childScene->decodeFilePath(sl->getPath());
  TFilePath slPath   = sl->getPath();
  std::string suffix = ResourceImporter::extractPsdSuffix(slPath);

  TFilePath path = m_importStrategy.process(m_parentScene, m_childScene,
                                            slPath);  // actualPath);
  if (m_importStrategy.aborted()) return;
  if (suffix != "") path = ResourceImporter::buildPsd(path, suffix);

  recordSource(sl, original, path);

  sl->setPath(path, false);  // m_parentScene->codeFilePath(actualPath), false);
  NameModifier nm(sl->getName());
  std::wstring levelName;
  for (;;) {
    levelName = nm.getNext();
    if (!parentLevelSet->hasLevel(levelName)) break;
  }
  assert(sl->getRefCount() > 0);
  sl->addRef();
  m_childScene->getLevelSet()->removeLevel(sl);
  sl->setName(levelName);
  bool ret = parentLevelSet->insertLevel(sl);
  assert(ret);
  if (m_levelSetFolder != TFilePath())
    parentLevelSet->moveLevelToFolder(m_levelSetFolder, sl);
  sl->setScene(m_parentScene);
  try {
    sl->load();
  } catch (...) {
  }

  // Check if the scene saved with the previous version AND the premultiply
  // option is set to PNG level setting
  if (m_childScene->getVersionNumber() <
      VersionNumber(71, 1)) {  // V1.4 = 71.0 , V1.5 = 71.1
    if (!path.isEmpty() && path.getType() == "png" &&
        sl->getProperties()->doPremultiply())
      sl->getProperties()->setDoPremultiply(false);
  }

  sl->release();
}

//---------------------------------------------------------------------------

template <class Level>
void ChildLevelResourceImporter::importModel(Level *level) {
  auto *levels = m_parentScene->getLevelSet();
  const auto path =
      m_importStrategy.process(m_parentScene, m_childScene, level->getPath());
  NameModifier names(level->getName());
  std::wstring name;
  do {
    name = names.getNext();
  } while (levels->hasLevel(name));
  TXshLevelP keepAlive(level);
  m_childScene->getLevelSet()->removeLevel(level);
  level->setName(name);
  level->setScene(m_parentScene);
  level->setPath(path, true);
  levels->insertLevel(level);
  if (!m_levelSetFolder.isEmpty())
    levels->moveLevelToFolder(m_levelSetFolder, level);
}

void ChildLevelResourceImporter::process(TXshAMLevel *level) {
  importModel(level);
}

void ChildLevelResourceImporter::process(TXshGlbLevel *level) {
  importModel(level);
}

void ChildLevelResourceImporter::process(TXshPaletteLevel *pl) {
  TLevelSet *parentLevelSet = m_parentScene->getLevelSet();

  TFilePath plPath = pl->getPath();

  TFilePath path =
      m_importStrategy.process(m_parentScene, m_childScene, plPath);
  if (m_importStrategy.aborted()) return;

  recordSource(pl, m_childScene->decodeFilePath(plPath), path);
  pl->setPath(path);
  NameModifier nm(pl->getName());
  std::wstring levelName;
  for (;;) {
    levelName = nm.getNext();
    if (!parentLevelSet->hasLevel(levelName)) break;
  }
  assert(pl->getRefCount() > 0);
  pl->addRef();
  m_childScene->getLevelSet()->removeLevel(pl);
  pl->setName(levelName);
  bool ret = parentLevelSet->insertLevel(pl);
  assert(ret);
  if (m_levelSetFolder != TFilePath())
    parentLevelSet->moveLevelToFolder(m_levelSetFolder, pl);
  pl->setScene(m_parentScene);
  try {
    pl->load();
  } catch (...) {
  }
  pl->release();
}

void ChildLevelResourceImporter::process(TXshSoundLevel *sl) {
  TLevelSet *parentLevelSet = m_parentScene->getLevelSet();
  TFilePath path =
      m_importStrategy.process(m_parentScene, m_childScene, sl->getPath());
  if (m_importStrategy.aborted()) return;
  recordSource(sl, m_childScene->decodeFilePath(sl->getPath()), path);
  sl->setPath(path);
  NameModifier nm(sl->getName());
  std::wstring levelName;
  for (;;) {
    levelName = nm.getNext();
    if (!parentLevelSet->hasLevel(levelName)) break;
  }
  assert(sl->getRefCount() > 0);
  sl->addRef();
  m_childScene->getLevelSet()->removeLevel(sl);
  sl->setName(levelName);
  bool ret = parentLevelSet->insertLevel(sl);
  assert(ret);
  if (m_levelSetFolder != TFilePath())
    parentLevelSet->moveLevelToFolder(m_levelSetFolder, sl);
  sl->setScene(m_parentScene);
  try {
    sl->loadSoundTrack();
  } catch (...) {
  }
  sl->release();
}

//===========================================================================
// loadChildLevel(parentScene, actualPath, row, col, importStrategy)
//---------------------------------------------------------------------------

TXshLevel *loadChildLevel(ToonzScene *parentScene, TFilePath actualPath,
                          int row, int &col,
                          ResourceImportDialog &importStrategy) {
  auto project = TProjectManager::instance()->loadSceneProject(actualPath);

  // In Tab mode we don't need the project. Otherwise if it is not available
  // we must exit
  if (!project && !TProjectManager::instance()->isTabModeEnabled()) return 0;

  // load the subxsheet
  ToonzScene scene;
  scene.loadTnzFile(actualPath);
  scene.setProject(project);
  std::wstring subSceneName = actualPath.getWideName();

  // camera settings. get the child camera ...
  TXsheet *childXsh = scene.getXsheet();
  TStageObjectId cameraId =
      childXsh->getStageObjectTree()->getCurrentCameraId();
  TStageObject *childCameraObject = childXsh->getStageObject(cameraId);
  TCamera *childCamera            = childCameraObject->getCamera();
  // ...and the parent camera...
  TXsheet *parentXsh = parentScene->getXsheet();
  cameraId           = parentXsh->getStageObjectTree()->getCurrentCameraId();
  TStageObject *cameraObject = parentXsh->getStageObject(cameraId);
  TCamera *camera            = cameraObject->getCamera();

  // if the camera settings are different ask the user
  const double eps = 0.00001;
  if (fabs(camera->getSize().lx - childCamera->getSize().lx) > eps ||
      fabs(camera->getSize().ly - childCamera->getSize().ly) > eps ||
      camera->getRes() != childCamera->getRes()) {
    QString question(QObject::tr(
        "The camera settings of the scene you are loading as sub-xsheet are "
        "different from those of your current scene. What you want to do?"));
    QList<QString> list;
    list.append(QObject::tr("Keep the sub-xsheet original camera settings."));
    list.append(QObject::tr(
        "Apply the current scene camera settings to the sub-xsheet."));
    int ret = DVGui::RadioButtonMsgBox(DVGui::WARNING, question, list);
    if (ret == 0) return 0;
    if (ret == 2) {
      childCamera->setRes(camera->getRes());
      childCamera->setSize(camera->getSize());
    }
  }

  ChildLevelResourceImporter childLevelResourceImporter(parentScene, &scene,
                                                        importStrategy);
  const auto libraryOrigin = LibraryCmd::templateProvenance(actualPath);
  childLevelResourceImporter.setLibraryOrigin(libraryOrigin);
  TFilePath dstFolder = importStrategy.getDstFolder();
  if (dstFolder != TFilePath()) {
    TLevelSet *levelSet      = parentScene->getLevelSet();
    TFilePath levelSetFolder = levelSet->createFolder(
        levelSet->getDefaultFolder() + dstFolder.getParentDir(),
        dstFolder.getWideName());
    childLevelResourceImporter.setLevelSetFolder(levelSetFolder);
  }

  SceneResources resources(&scene, childXsh);
  resources.accept(&childLevelResourceImporter);
  if (importStrategy.aborted()) return nullptr;

  scene.setProject(parentScene->getProject());
  std::vector<TXshChildLevel *> childLevels;
  for (int i = 0; i < scene.getLevelSet()->getLevelCount(); i++)
    if (TXshChildLevel *cl = scene.getLevelSet()->getLevel(i)->getChildLevel())
      childLevels.push_back(cl);
  for (int i = 0; i < (int)childLevels.size(); i++) {
    TXshChildLevel *cl = childLevels[i];
    cl->renewCastId();
    NameModifier name(cl->getName());
    std::wstring uniqueName;
    do { uniqueName = name.getNext(); }
    while (parentScene->getLevelSet()->hasLevel(uniqueName));
    cl->addRef();
    scene.getLevelSet()->removeLevel(cl);
    cl->setName(uniqueName);
    parentScene->getLevelSet()->insertLevel(cl);
    cl->release();
  }

  TXshChildLevel *childLevel =
      parentScene->createNewLevel(CHILD_XSHLEVEL, subSceneName)
          ->getChildLevel();
  childLevel->setLibraryProvenance(libraryOrigin);

  int frameCount = scene.getXsheet()->getFrameCount();
  childXsh->setScene(parentScene);
  if (frameCount <= 0) frameCount = 1;
  int dummy, lastOldRow;
  parentXsh->getCellRange(col, dummy, lastOldRow);

  childLevel->setXsheet(childXsh);
  childXsh->getStageObjectTree()->invalidateAll();

  bool shiftColumn = beforeCellsInsert(parentXsh, row, col, frameCount,
                                       TXshColumn::eLevelType);
  if (!shiftColumn) parentXsh->insertCells(row, col, frameCount);

  for (int i = 0; i < frameCount; i++)
    parentXsh->setCell(row + i, col, TXshCell(childLevel, TFrameId(1 + i)));

  for (int i = 0; i < parentScene->getLevelSet()->getLevelCount(); i++)
    parentScene->getLevelSet()->getLevel(i)->setScene(parentScene);

  // Inform the cache fx command that a scene was loaded
  CacheFxCommand::instance()->onSceneLoaded();

  return childLevel;
}

//===========================================================================
// class LoadSubSceneUndo
//---------------------------------------------------------------------------
/*! Undoes the load of a scene as a sub-xsheet (loadChildLevel()) as one
    step: it takes out of the xsheet the columns the load added (giving back
    an empty column it replaced), clears the cells it set in the columns that
    were there, and takes the new levels out of the cast. Redo puts the same
    columns, cells and levels back. The files imported in the project stay,
    as for the other loaded levels.                                        */

class LoadSubSceneUndo final : public TUndo {
public:
  struct ColumnEntry {
    int m_index;
    TXshColumnP m_column;
    std::string m_name;  //!< explicit name of the column stage object
    bool m_terminal;     //!< the column fx is connected to the xsheet node
  };
  struct CellsEntry {
    TXshColumnP m_column;  //!< a column that was there before the load
    int m_row;
    std::vector<TXshCell> m_cells;
    std::string m_oldName, m_newName;  //!< of the column stage object
  };
  struct LevelEntry {
    TXshLevelP m_level;
    TFilePath m_folder;  //!< its cast folder
  };

  TXsheetP m_xsh;
  std::wstring m_levelName;
  std::vector<ColumnEntry> m_oldColumns;  //!< replaced, by old index
  std::vector<ColumnEntry> m_newColumns;  //!< added, by new index
  std::vector<CellsEntry> m_cells;        //!< set in the columns kept
  std::vector<LevelEntry> m_levels;       //!< added to the cast
  std::set<TXshLevel *> m_levelSet;       //!< the same levels
  TFilePath m_castFolderParent;  //!< the cast folder created by the load
  std::wstring m_castFolderName;
  bool m_hasSound;

  LoadSubSceneUndo(TXsheet *xsh, const std::wstring &levelName)
      : m_xsh(xsh), m_levelName(levelName), m_hasSound(false) {}

  bool isEmpty() const {
    return m_newColumns.empty() && m_cells.empty() && m_levels.empty();
  }

  static int columnIndex(TXsheet *xsh, TXshColumn *column) {
    for (int c = 0; c < xsh->getColumnCount(); c++)
      if (xsh->getColumn(c) == column) return c;
    return -1;
  }

  static void setColumnName(TXsheet *xsh, int col, const std::string &name) {
    xsh->getStageObject(TStageObjectId::ColumnId(col))->setName(name);
  }

  static void insertColumn(TXsheet *xsh, const ColumnEntry &entry) {
    TXshColumn *column = entry.m_column.getPointer();
    xsh->insertColumn(entry.m_index, column);
    // insertColumn() connects the fx to the xsheet node: keep its state
    TFx *fx = column->getFx();
    if (fx && !column->getPaletteColumn()) {
      FxDag *fxDag = xsh->getFxDag();
      if (entry.m_terminal)
        fxDag->addToXsheet(fx);
      else
        fxDag->removeFromXsheet(fx);
    }
    setColumnName(xsh, entry.m_index, entry.m_name);
  }

  TLevelSet *getLevelSet() const {
    return TApp::instance()->getCurrentScene()->getScene()->getLevelSet();
  }

  void notify() const {
    TApp *app = TApp::instance();
    app->getCurrentXsheet()->notifyXsheetChanged();
    if (m_hasSound) app->getCurrentXsheet()->notifyXsheetSoundChanged();
    app->getCurrentScene()->notifyCastChange();
    app->getCurrentScene()->setDirtyFlag(true);
  }

  void undo() const override {
    TXsheet *xsh = m_xsh.getPointer();

    // the cells set in the columns that were there
    for (const CellsEntry &entry : m_cells) {
      int col = columnIndex(xsh, entry.m_column.getPointer());
      if (col < 0) continue;
      int count = (int)entry.m_cells.size();
      for (int i = 0; i < count;) {
        if (!m_levelSet.count(entry.m_cells[i].m_level.getPointer())) {
          i++;
          continue;
        }
        int j = i + 1;
        while (j < count &&
               m_levelSet.count(entry.m_cells[j].m_level.getPointer()))
          j++;
        xsh->clearCells(entry.m_row + i, col, j - i);
        i = j;
      }
      setColumnName(xsh, col, entry.m_oldName);
    }
    // the added columns, from the last one, then the replaced ones back
    for (auto it = m_newColumns.rbegin(); it != m_newColumns.rend(); ++it)
      xsh->removeColumn(it->m_index);
    for (const ColumnEntry &entry : m_oldColumns) insertColumn(xsh, entry);
    xsh->updateFrameCount();

    // the cast
    TApp *app           = TApp::instance();
    TLevelSet *levelSet = getLevelSet();
    for (auto it = m_levels.rbegin(); it != m_levels.rend(); ++it) {
      TXshLevel *level = it->m_level.getPointer();
      if (app->getCurrentLevel()->getLevel() == level)
        app->getCurrentLevel()->setLevel(0);
      levelSet->removeLevel(level);
    }
    if (!m_castFolderName.empty()) {
      TFilePath folder = m_castFolderParent + m_castFolderName;
      std::vector<TXshLevel *> folderLevels;
      std::vector<TFilePath> subFolders;
      levelSet->listLevels(folderLevels, folder);
      levelSet->listFolders(subFolders, folder);
      if (folderLevels.empty() && subFolders.empty())
        levelSet->removeFolder(folder);
    }
    notify();
  }

  void redo() const override {
    TXsheet *xsh = m_xsh.getPointer();

    // the cast
    TLevelSet *levelSet = getLevelSet();
    if (!m_castFolderName.empty())
      levelSet->createFolder(m_castFolderParent, m_castFolderName);
    for (const LevelEntry &entry : m_levels) {
      TXshLevel *level = entry.m_level.getPointer();
      levelSet->insertLevel(level);
      if (entry.m_folder != TFilePath() &&
          entry.m_folder != levelSet->getFolder(level)) {
        std::vector<TFilePath> folders;
        levelSet->listFolders(folders, entry.m_folder.getParentDir());
        if (std::find(folders.begin(), folders.end(), entry.m_folder) !=
            folders.end())
          levelSet->moveLevelToFolder(entry.m_folder, level);
      }
    }

    // the replaced columns, from the last one, then the added ones
    for (auto it = m_oldColumns.rbegin(); it != m_oldColumns.rend(); ++it)
      xsh->removeColumn(it->m_index);
    for (const ColumnEntry &entry : m_newColumns) insertColumn(xsh, entry);
    for (const CellsEntry &entry : m_cells) {
      int col = columnIndex(xsh, entry.m_column.getPointer());
      if (col < 0 || entry.m_cells.empty()) continue;
      xsh->setCells(entry.m_row, col, (int)entry.m_cells.size(),
                    &entry.m_cells[0]);
      setColumnName(xsh, col, entry.m_newName);
    }
    xsh->updateFrameCount();
    notify();
  }

  int getSize() const override {
    int cellCount = 0;
    for (const CellsEntry &entry : m_cells)
      cellCount += (int)entry.m_cells.size();
    return sizeof(*this) + cellCount * sizeof(TXshCell) +
           (int)(m_newColumns.size() + m_levels.size()) * 256;
  }

  QString getHistoryString() override {
    return UiTranslations::text(QObject::tr("Load Sub-xsheet  %1"))
        .arg(QString::fromStdWString(m_levelName));
  }
  int getHistoryType() override { return HistoryType::Xsheet; }
};

//===========================================================================
// class SubSceneLoadRecorder
//---------------------------------------------------------------------------
/*! Records the columns and the cast of the current xsheet before a scene is
    loaded as a sub-xsheet, then compares them after the load to register a
    LoadSubSceneUndo for what it added.                                    */

class SubSceneLoadRecorder {
  ToonzScene *m_scene;
  TXsheetP m_xsh;
  std::vector<TXshColumnP> m_columns;
  std::vector<std::string> m_names;
  std::vector<bool> m_terminal;
  std::set<TXshLevel *> m_levels;
  TFilePath m_castFolderParent;
  std::wstring m_castFolderName;
  bool m_castFolderExisted;

  static std::string getColumnName(TXsheet *xsh, int col) {
    TStageObject *obj = xsh->getStageObjectTree()->getStageObject(
        TStageObjectId::ColumnId(col), false);
    if (!obj) return std::string();
    std::string name = obj->getName();
    return name == TStageObjectId::ColumnId(col).toString() ? std::string()
                                                            : name;
  }

  static bool isTerminal(TXsheet *xsh, TXshColumn *column) {
    TFx *fx = column->getFx();
    return fx && xsh->getFxDag()->getTerminalFxs()->containsFx(fx);
  }

  bool hasCastFolder() const {
    if (m_castFolderName.empty()) return false;
    std::vector<TFilePath> folders;
    m_scene->getLevelSet()->listFolders(folders, m_castFolderParent);
    return std::find(folders.begin(), folders.end(),
                     m_castFolderParent + m_castFolderName) != folders.end();
  }

public:
  //! \b castFolderParent and \b castFolderName are the cast folder the load
  //! may create (see loadChildLevel()), or empty.
  SubSceneLoadRecorder(ToonzScene *scene, const TFilePath &castFolderParent,
                       const std::wstring &castFolderName)
      : m_scene(scene)
      , m_xsh(scene->getXsheet())
      , m_castFolderParent(castFolderParent)
      , m_castFolderName(castFolderName)
      , m_castFolderExisted(false) {
    TXsheet *xsh = m_xsh.getPointer();
    for (int c = 0; c < xsh->getColumnCount(); c++) {
      TXshColumn *column = xsh->getColumn(c);
      m_columns.push_back(column);
      m_names.push_back(getColumnName(xsh, c));
      m_terminal.push_back(column && isTerminal(xsh, column));
    }
    TLevelSet *levelSet = scene->getLevelSet();
    for (int i = 0; i < levelSet->getLevelCount(); i++)
      m_levels.insert(levelSet->getLevel(i));
    m_castFolderExisted = hasCastFolder();
  }

  //! Registers the undo of what the load added.
  void addUndo(TXshLevel *childLevel, bool rollback = false) {
    if (m_scene->getXsheet() != m_xsh.getPointer()) return;
    TXsheet *xsh = m_xsh.getPointer();
    std::unique_ptr<LoadSubSceneUndo> undo(new LoadSubSceneUndo(
        xsh, childLevel ? childLevel->getName() : std::wstring()));

    // the cast entries added
    TLevelSet *levelSet = m_scene->getLevelSet();
    for (int i = 0; i < levelSet->getLevelCount(); i++) {
      TXshLevel *level = levelSet->getLevel(i);
      if (!level || m_levels.count(level)) continue;
      LoadSubSceneUndo::LevelEntry entry;
      entry.m_level  = level;
      entry.m_folder = levelSet->getFolder(level);
      undo->m_levels.push_back(entry);
      undo->m_levelSet.insert(level);
      if (level->getSoundLevel()) undo->m_hasSound = true;
    }

    // the columns replaced (empty columns of another type) and added
    std::set<TXshColumn *> oldColumns, newColumns;
    for (const TXshColumnP &column : m_columns)
      oldColumns.insert(column.getPointer());
    for (int c = 0; c < xsh->getColumnCount(); c++)
      newColumns.insert(xsh->getColumn(c));
    for (int i = 0; i < (int)m_columns.size(); i++) {
      if (!m_columns[i] || newColumns.count(m_columns[i].getPointer()))
        continue;
      LoadSubSceneUndo::ColumnEntry entry = {i, m_columns[i], m_names[i],
                                             m_terminal[i]};
      undo->m_oldColumns.push_back(entry);
    }
    for (int c = 0; c < xsh->getColumnCount(); c++) {
      TXshColumn *column = xsh->getColumn(c);
      if (!column) continue;
      if (!oldColumns.count(column)) {
        LoadSubSceneUndo::ColumnEntry entry = {c, column, getColumnName(xsh, c),
                                               isTerminal(xsh, column)};
        undo->m_newColumns.push_back(entry);
        continue;
      }
      // the cells of the new levels in a column that was there
      TXshCellColumn *cellColumn = column->getCellColumn();
      int r0 = 0, r1 = -1;
      if (!cellColumn || !cellColumn->getRange(r0, r1)) continue;
      int first = -1, last = -1;
      for (int r = r0; r <= r1; r++)
        if (undo->m_levelSet.count(
                cellColumn->getCell(r).m_level.getPointer())) {
          if (first < 0) first = r;
          last = r;
        }
      if (first < 0) continue;
      LoadSubSceneUndo::CellsEntry entry;
      entry.m_column = column;
      entry.m_row    = first;
      entry.m_cells.resize(last - first + 1);
      xsh->getCells(first, c, last - first + 1, &entry.m_cells[0]);
      for (int i = 0; i < (int)m_columns.size(); i++)
        if (m_columns[i].getPointer() == column) entry.m_oldName = m_names[i];
      entry.m_newName = getColumnName(xsh, c);
      undo->m_cells.push_back(entry);
    }
    if (undo->isEmpty()) {
      if (rollback && !m_castFolderExisted && hasCastFolder())
        m_scene->getLevelSet()->removeFolder(m_castFolderParent + m_castFolderName);
      return;
    }

    if (!m_castFolderExisted && hasCastFolder()) {
      undo->m_castFolderParent = m_castFolderParent;
      undo->m_castFolderName   = m_castFolderName;
    }
    if (rollback) undo->undo();
    else TUndoManager::manager()->add(undo.release());
  }
};

//===========================================================================
// loadLevel(scene, path, castFolder, row, col)
// (path can be coded path)
// for loading the all types of level other than scene/palette/sound
//---------------------------------------------------------------------------

TFilePath saveRepairedAMModel(const TFilePath &source,
                              const otam::MixedBiasRepair &repair) {
  const QFileInfo info(source.getQString());
  QWidget *parent = QApplication::activeModalWidget();
  if (!parent) parent = TApp::instance()->getMainWindow();
  QMessageBox prompt(
      QMessageBox::Warning, QObject::tr("Repair A:M Model"),
      QObject::tr("'%1' contains %n control point record(s) that mix a "
                  "default spline tangent with a custom one.",
                  nullptr, int(repair.count))
          .arg(info.fileName()),
      QMessageBox::Cancel, parent);
  prompt.setTextFormat(Qt::PlainText);
  prompt.setInformativeText(
      QObject::tr("The first affected control point is %1 on line %2. "
                  "OT3D can expand the default values and load a corrected "
                  "copy while keeping the original file intact.")
          .arg(qlonglong(repair.firstPoint))
          .arg(qulonglong(repair.firstLine)));
  auto *save = prompt.addButton(QObject::tr("Save Repaired Copy…"),
                                QMessageBox::AcceptRole);
  prompt.setDefaultButton(QMessageBox::Cancel);
  prompt.exec();
  if (prompt.clickedButton() != save) return TFilePath();

  QString suggested = info.dir().filePath(info.completeBaseName() +
                                          QStringLiteral("_repaired.mdl"));
  while (true) {
    QString path = QFileDialog::getSaveFileName(
        parent, QObject::tr("Save Repaired A:M Model"), suggested,
        QObject::tr("Animation:Master Models (*.mdl)"), nullptr,
        QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return TFilePath();
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".mdl");
    const QFileInfo destination(path);
    if (destination.suffix().compare(QStringLiteral("mdl"),
                                     Qt::CaseInsensitive) != 0 ||
        destination.exists() || destination.isSymLink()) {
      DVGui::warning(
          QObject::tr("Choose a new file name with the .mdl extension."));
      suggested = path;
      continue;
    }

    QTemporaryFile file(
        destination.dir().filePath(QStringLiteral(".ot3d-am-repair-XXXXXX")));
    const auto size = qint64(repair.source.size());
    path            = destination.absoluteFilePath();
    // Publish the complete copy with a rename that cannot replace a file.
    if (!file.open() || file.write(repair.source.data(), size) != size ||
        !file.flush() || !file.rename(path))
      throw TException(
          QObject::tr("Could not save the repaired model to %1.\n%2")
              .arg(path, file.errorString())
              .toStdWString());
    file.setAutoRemove(false);
    const TFilePath repaired(path.toStdWString());
    FileBrowser::refreshFolder(repaired.getParentDir());
    return repaired;
  }
}

TXshLevel *loadLevel(
    ToonzScene *scene, const IoCmd::LoadResourceArguments::ResourceData &rd,
    const TFilePath &castFolder, int row0, int &col0, int row1, int &col1,
    bool expose, std::vector<TFrameId> &fIds, TFrameId xFrom = TFrameId(),
    TFrameId xTo = TFrameId(), std::wstring levelName = L"", int step = -1,
    int inc = -1, int frameCount = -1, bool doesFileActuallyExist = true,
    const std::optional<std::array<double, 3>> &modelPosition = std::nullopt,
    const otam::ChoreographyInstance *choreographyInstance    = nullptr,
    const ProjectPlacement *projectPlacement                  = nullptr) {
  TFilePath actualPath = scene->decodeFilePath(rd.m_path);

  LoadLevelUndo *undo                  = 0;
  LoadAndReplaceLevelUndo *replaceUndo = 0;

  TXsheet *xsh = scene->getXsheet();

  TFileType::Type type = TFileType::getInfo(actualPath);
  // try to find the level with the same path in the Scene Cast. If found, reuse
  // it
  TXshLevel *xl     = getLevelByPath(scene, actualPath);
  bool isFirstTime  = !xl;
  std::wstring name = actualPath.getWideName();

  bool retainSvg = false;
  if (isFirstTime && !scene->isLoading() && actualPath.getType() == "svg") {
    const int choice = DVGui::MsgBox(
        QObject::tr("Keep the original SVG as a read-only level or convert "
                    "it to editable Toonz vectors?"),
        QObject::tr("Open as SVG Level"),
        QObject::tr("Convert to Toonz Vector Level"), QObject::tr("Cancel"), 0);
    if (choice != 1 && choice != 2) return nullptr;
    retainSvg = choice == 1;
  }

  const bool removeUnused =
      isFirstTime && expose && !modelPosition && !choreographyInstance &&
      !projectPlacement &&
      Preferences::instance()->isAutoRemoveUnusedLevelsEnabled();
  // Keep the previous cast entry until the new source has loaded.
  const bool deferRemoval = actualPath.getType() == "mdl" || retainSvg;
  if (removeUnused && !deferRemoval) {
    removeSameNamedUnusedLevel(scene, actualPath, levelName);
  }

  IoCmd::ConvertingPopup *convertingPopup = new IoCmd::ConvertingPopup(
      TApp::instance()->getMainWindow(),
      QString::fromStdWString(name) +
          QString::fromStdString(actualPath.getDottedType()));

  convertingPopup->hide();  // Should be unnecessary

  if (!xl) {
    try {
      std::string format = actualPath.getType();
      if (format == "tzp" || format == "tzu") convertingPopup->show();

      auto readLevel = [&]() -> TXshLevel * {
        if (retainSvg)
          return SvgLevel::loadRetainedLevel(scene, actualPath, levelName);
        const auto *options = rd.m_options ? &*rd.m_options : nullptr;
        // The SVG-to-PLI converter reads its own frame list.
        if (format != "svg" && !fIds.empty() && doesFileActuallyExist)
          return scene->loadLevel(actualPath, options, levelName, fIds);
        return scene->loadLevel(actualPath, options);
      };
      try {
        xl = readLevel();
      } catch (const AMModelRepairNeeded &e) {
        actualPath = saveRepairedAMModel(actualPath, e.repair);
        if (actualPath.isEmpty()) return nullptr;
        xl = readLevel();
      }
      if (!xl) {
        error("Failed to create level " + toQString(actualPath) +
              " : this filetype is not supported.");
        return 0;
      }

      if (removeUnused && deferRemoval)
        removeSameNamedUnusedLevel(scene, actualPath, levelName, xl);

      TXshSimpleLevel *sl = xl->getSimpleLevel();
      if (sl && sl->isReadOnly() &&
          (sl->getType() == PLI_XSHLEVEL || sl->getType() == TZP_XSHLEVEL ||
           sl->getType() == OVL_XSHLEVEL)) {
        TLevelSet *levelSet = new TLevelSet;
        levelSet->insertLevel(sl);
        VersionControlManager::instance()->setFrameRange(levelSet, true);
      }

      if (convertingPopup->isVisible()) convertingPopup->hide();
    } catch (TException &e) {
      if (convertingPopup->isVisible()) convertingPopup->hide();

      QString msg = QString::fromStdWString(e.getMessage());
      if (type == TFileType::AUDIO_LEVEL)
        error(QObject::tr("Could not load audio:\n%1\n\n"
                          "Check that the file is readable, or re-export it as "
                          "a PCM WAV file and load it again.")
                  .arg(msg));
      else if (msg == QString("Old 4.1 Palette"))
        error("It is not possible to load the level " + toQString(actualPath) +
              " because its version is not supported.");
      else
        error(QString::fromStdWString(e.getMessage()));

      return 0;
    }

    if (xl->getSimpleLevel() &&
        xl->getSimpleLevel()->getProperties()->isForbidden()) {
      error("It is not possible to load the level " + toQString(actualPath) +
            " because its version is not supported.");
      scene->getLevelSet()->removeLevel(xl);
      return 0;
    }

    if (castFolder != TFilePath())
      scene->getLevelSet()->moveLevelToFolder(castFolder, xl);

    History::instance()->addItem(actualPath);

    if (row1 == -1 && col1 == -1) {
      undo = new LoadLevelUndo();
      undo->setLevel(xl);
      undo->setLevelSetFolder(castFolder);
      undo->setIsFirstTime(isFirstTime);
    }
  }
  // if the level can be obtained (from scene cast or file)
  if (xl) {
    // placing in the xsheet
    if (expose) {
      // lo importo nell'xsheet
      if (!undo) {
        undo = new LoadLevelUndo();
        undo->setLevel(xl);
        undo->setIsFirstTime(isFirstTime);
      }

      int levelType = xl->getType();
      TXshColumn::ColumnType newLevelColumnType =
          TXshColumn::toColumnType(levelType);
      const int columnCountBefore = scene->getXsheet()->getColumnCount();
      bool columnInserted = false;
      auto *target        = scene->getXsheet()->getColumn(col0);
      if (modelPosition || choreographyInstance || projectPlacement) {
        xsh->insertColumn(col0);
        columnInserted = true;
      } else if (target && target->getCellColumn() && !target->isEmpty()) {
        int first, last;
        target->getCellColumn()->getRange(first, last);
        const auto &old = target->getCellColumn()->getCell(first);
        if (!old.isEmpty() && nativeModelColumnKind(old.m_level->getType()) !=
                                  nativeModelColumnKind(levelType)) {
          scene->getXsheet()->insertColumn(col0);
          columnInserted = true;
        }
      }
      columnInserted =
          beforeCellsInsert(scene->getXsheet(), row0, col0, xl->getFrameCount(),
                            newLevelColumnType) ||
          columnInserted;

      scene->getXsheet()->exposeLevel(row0, col0, xl, fIds, xFrom, xTo, step,
                                      inc, frameCount, doesFileActuallyExist);

      if (frameCount > 0)
        undo->setCells(scene->getXsheet(), row0, col0, frameCount);
      else
        undo->setCells(scene->getXsheet(), row0, col0, xl->getFrameCount());
      undo->setColumnInserted(columnInserted);
      undo->setColumnCountBefore(columnCountBefore);
      if (modelPosition) {
        placeModel(xsh, col0, *modelPosition);
        undo->setModelPosition(*modelPosition);
      }
      if (projectPlacement) {
        projectPlacement->apply(xsh, col0, TXshLevelP(xl));
        undo->setProjectPlacement(*projectPlacement);
      }
      if (choreographyInstance) {
        placeChoreographyModel(xsh, col0, *choreographyInstance);
        undo->setChoreographyInstance(*choreographyInstance);
      }
    }
    if ((row1 != -1 || col1 != -1) && xl->getSimpleLevel())
      replaceUndo = new LoadAndReplaceLevelUndo(xl->getSimpleLevel(), row0,
                                                col0, row1, col1);
  }

  if (undo) TUndoManager::manager()->add(undo);

  if (replaceUndo) TUndoManager::manager()->add(replaceUndo);

  return xl;
}

//===========================================================================
// loadExrBinding(scene, path, binding, castFolder, row, col)
//
// A selected EXR part/layer cannot pass through loadLevel(): its historical
// path-only lookup would collapse every image in the document onto one level.
// Keep the established load/expose/undo behavior, but use selector-aware EXR
// lookup and construction.
//---------------------------------------------------------------------------

TXshLevel *loadExrBinding(
    ToonzScene *scene, const IoCmd::LoadResourceArguments::ResourceData &rd,
    const ExrLevel::Binding &binding, const TFilePath &castFolder, int row0,
    int &col0, bool expose, const std::vector<TFrameId> &requestedFids,
    TFrameId xFrom, TFrameId xTo, const std::wstring &requestedLevelName,
    int step, int inc, int frameCount, bool doesFileActuallyExist) {
  const TFilePath actualPath = scene->decodeFilePath(rd.m_path);

  TXshExrLevel *exrLevel =
      ExrLevel::findRetainedLevel(scene, actualPath, binding);
  const bool isFirstTime = !exrLevel;

  std::wstring levelName = requestedLevelName.empty() ? actualPath.getWideName()
                                                      : requestedLevelName;
  if (!binding.label.empty()) levelName += L" [" + binding.label + L"]";

  if (!exrLevel) {
    try {
      exrLevel = ExrLevel::loadRetainedLevel(
          scene, actualPath, binding, levelName, requestedFids,
          rd.m_options ? &*rd.m_options : nullptr);
    } catch (TException &e) {
      error(QString::fromStdWString(e.getMessage()));
      return nullptr;
    } catch (const std::exception &e) {
      error(QString::fromUtf8(e.what()));
      return nullptr;
    }
    if (!exrLevel) return nullptr;

    if (exrLevel->isReadOnly()) {
      TLevelSet *levelSet = new TLevelSet;
      levelSet->insertLevel(exrLevel);
      VersionControlManager::instance()->setFrameRange(levelSet, true);
    }

    if (castFolder != TFilePath())
      scene->getLevelSet()->moveLevelToFolder(castFolder, exrLevel);

    if (exrLevel->getProperties()->isForbidden()) {
      error(UiTranslations::text(QObject::tr("It is not possible to load the level %1 because its "
                        "version is not supported."))
                .arg(toQString(actualPath)));
      scene->getLevelSet()->removeLevel(exrLevel);
      return nullptr;
    }

    History::instance()->addItem(actualPath);
  }

  TXshLevel *xl       = exrLevel;
  LoadLevelUndo *undo = nullptr;
  if (isFirstTime) {
    undo = new LoadLevelUndo();
    undo->setLevel(xl);
    undo->setLevelSetFolder(castFolder);
    undo->setIsFirstTime(true);
  }

  if (expose) {
    if (!undo) {
      undo = new LoadLevelUndo();
      undo->setLevel(xl);
      undo->setIsFirstTime(false);
    }

    std::vector<TFrameId> fids = requestedFids;
    if (fids.empty()) exrLevel->getFids(fids);

    const int columnCountBefore = scene->getXsheet()->getColumnCount();
    const bool columnInserted   = beforeCellsInsert(
        scene->getXsheet(), row0, col0, exrLevel->getFrameCount(),
        TXshColumn::toColumnType(exrLevel->getType()));
    scene->getXsheet()->exposeLevel(row0, col0, exrLevel, fids, xFrom, xTo,
                                    step, inc, frameCount,
                                    doesFileActuallyExist);

    const int exposedCount =
        frameCount > 0 ? frameCount : exrLevel->getFrameCount();
    undo->setCells(scene->getXsheet(), row0, col0, exposedCount);
    undo->setColumnInserted(columnInserted);
    undo->setColumnCountBefore(columnCountBefore);
  }

  if (undo) TUndoManager::manager()->add(undo);
  return xl;
}

//===========================================================================
// loadResource(scene, path, castFolder, row, col, expose)
//---------------------------------------------------------------------------

TXshLevel *loadResource(
    ToonzScene *scene, const IoCmd::LoadResourceArguments::ResourceData &rd,
    const TFilePath &castFolder, int row0, int &col0, int row1, int &col1,
    bool expose, std::vector<TFrameId> fIds = std::vector<TFrameId>(),
    TFrameId xFrom = TFrameId(), TFrameId xTo = TFrameId(),
    std::wstring levelName = L"", int step = -1, int inc = -1,
    int frameCount = -1, bool doesFileActuallyExist = true,
    const std::optional<std::array<double, 3>> &modelPosition = std::nullopt) {
  IoCmd::LoadResourceArguments::ResourceData actualRd(rd);
  actualRd.m_path = scene->decodeFilePath(rd.m_path);

  TFileType::Type type = TFileType::getInfo(actualRd.m_path);
  if (TFileType::isModelLevel(type)) {
    actualRd.m_options = boost::none;
    fIds.assign(1, TFrameId(1));
    // Drawing subsequences, DPI and arrangement settings do not describe a
    // native model. All entry points expose its single identifier unchanged.
    return loadLevel(scene, actualRd, castFolder, row0, col0, row1, col1,
                     expose, fIds, TFrameId(1), TFrameId(1), levelName, 1, 1, 1,
                     true, modelPosition);
  }
  return (type == TFileType::PALETTE_LEVEL)
             ? loadPalette(scene, actualRd.m_path, castFolder, row0, col0)
             : loadLevel(scene, actualRd, castFolder, row0, col0, row1, col1,
                         expose, fIds, xFrom, xTo, levelName, step, inc,
                         frameCount, doesFileActuallyExist);
}

//===========================================================================

enum ExposeType { eOverWrite, eShiftCells, eNone };

//===========================================================================
// class ExposeLevelUndo
//---------------------------------------------------------------------------

class ExposeLevelUndo final : public TUndo {
  TXshSimpleLevelP m_sl;
  std::vector<TXshCell> m_oldCells;
  std::vector<TFrameId> m_fids;
  int m_row;
  int m_col;
  int m_frameCount;
  bool m_insertEmptyColumn;
  int m_columnCountBefore = (std::numeric_limits<int>::max)();
  ExposeType m_type;

public:
  ExposeLevelUndo(TXshSimpleLevel *sl, int row, int col, int frameCount,
                  bool insertEmptyColumn, ExposeType type = eNone)
      : m_sl(sl)
      , m_row(row)
      , m_col(col)
      , m_frameCount(frameCount)
      , m_insertEmptyColumn(insertEmptyColumn)
      , m_fids()
      , m_type(type) {
    if (type == eOverWrite) {
      TXsheet *xsh = TApp::instance()->getCurrentXsheet()->getXsheet();
      int r;
      for (r = row; r < frameCount + row; r++)
        m_oldCells.push_back(xsh->getCell(r, col));
    }
  }

  void setFids(const std::vector<TFrameId> &fids) { m_fids = fids; }
  void setColumnCountBefore(int count) { m_columnCountBefore = count; }

  void undo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    if (m_insertEmptyColumn) {
      xsh->removeColumn(m_col);
      removeColumnsCreatedPast(xsh, m_columnCountBefore);
    } else {
      xsh->removeCells(m_row, m_col, m_frameCount);
      if (m_type == eNone) xsh->insertCells(m_row, m_col, m_frameCount);
      if (m_type == eOverWrite) {
        xsh->insertCells(m_row, m_col, m_frameCount);
        if (!m_oldCells.empty())
          xsh->setCells(m_row, m_col, m_frameCount, &m_oldCells[0]);
      }
      removeColumnsCreatedPast(xsh, m_columnCountBefore);
    }
    app->getCurrentXsheet()->notifyXsheetChanged();
  }

  void redo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    if (m_insertEmptyColumn) xsh->insertColumn(m_col);
    int frameCount = 0;
    if (!m_fids.empty()) {
      if (m_type == eShiftCells) xsh->insertCells(m_row, m_col, m_frameCount);
      frameCount = (int)m_fids.size();
      std::vector<TFrameId>::const_iterator it;
      int row = m_row;
      for (it = m_fids.begin(); it != m_fids.end(); ++it) {
        xsh->setCell(row, m_col, TXshCell(m_sl.getPointer(), *it));
        ++row;
      }
    } else {
      xsh->removeCells(m_row, m_col, m_frameCount);
      frameCount = xsh->exposeLevel(m_row, m_col, m_sl.getPointer());
    }
    app->getCurrentXsheet()->notifyXsheetChanged();
  }

  int getSize() const override { return sizeof *this; }

  QString getHistoryString() override {
    return UiTranslations::text(QObject::tr("Expose Level  %1"))
        .arg(QString::fromStdWString(m_sl->getName()));
  }
};

//===========================================================================
// class ExposeCommentUndo
//---------------------------------------------------------------------------

class ExposeCommentUndo final : public TUndo {
  TXshSoundTextColumnP m_soundtextColumn;
  int m_col;
  bool m_insertEmptyColumn;
  QString m_columnName;

public:
  ExposeCommentUndo(TXshSoundTextColumn *soundtextColumn, int col,
                    bool insertEmptyColumn, QString columnName)
      : m_soundtextColumn(soundtextColumn)
      , m_col(col)
      , m_insertEmptyColumn(insertEmptyColumn)
      , m_columnName(columnName) {}

  void undo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    xsh->removeColumn(m_col);
    if (!m_insertEmptyColumn) xsh->insertColumn(m_col);
    app->getCurrentXsheet()->notifyXsheetChanged();
  }

  void redo() const override {
    TApp *app    = TApp::instance();
    TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
    if (m_insertEmptyColumn) xsh->insertColumn(m_col);
    xsh->insertColumn(m_col, m_soundtextColumn.getPointer());

    // Setto il nome di dafult della colonna al nome del file magpie.
    TStageObject *obj = xsh->getStageObject(TStageObjectId::ColumnId(m_col));
    std::string str   = m_columnName.toStdString();
    obj->setName(str);

    app->getCurrentXsheet()->notifyXsheetChanged();
  }

  int getSize() const override { return sizeof *this; }
};

//=============================================================================

// This class is intended to serve as inhibitor for Previewer and SwatchViewer's
// activity
class RenderingSuspender {
public:
  RenderingSuspender() {
    Previewer::suspendRendering(true);
    PreviewFxManager::suspendRendering(true);
    SwatchViewer::suspendRendering(true);
  }

  ~RenderingSuspender() {
    Previewer::suspendRendering(false);
    PreviewFxManager::suspendRendering(false);
    SwatchViewer::suspendRendering(false);
  }
};

//=============================================================================

inline TPaletteP dirtyWhite(const TPaletteP &plt) {
  TPaletteP out = TPaletteP(plt->clone());
  for (int i = 0; i < out->getStyleCount(); i++) {
    if (out->getStyle(i)->getMainColor() == TPixel::White) {
      out->getStyle(i)->setMainColor(TPixel(254, 254, 254, 255));
    }
  }
  return out;
}

}  // namespace

//===========================================================================
// IoCmd::saveSceneIfNeeded(message)
//---------------------------------------------------------------------------

namespace {
IoCmd::SceneTransitionGuard *activeSceneTransition = nullptr;
}

IoCmd::SceneTransitionGuard::SceneTransitionGuard() {
  if (activeSceneTransition) return;
  m_scene = TApp::instance()->getCurrentScene()->retainScene();
  m_admitted = true;
  activeSceneTransition = this;
}

IoCmd::SceneTransitionGuard::~SceneTransitionGuard() {
  if (!m_admitted) return;
  if (m_iconsPaused) IconGenerator::instance()->resumeAfterSceneChange();
  m_scene.reset();
  activeSceneTransition = nullptr;
}

bool IoCmd::SceneTransitionGuard::pauseIcons() {
  if (!m_admitted) return false;
  if (m_iconsPaused) return true;
  m_iconsPaused = IconGenerator::instance()->pauseForSceneChange();
  if (!m_iconsPaused)
    DVGui::error(QObject::tr("Unable to prepare thumbnail rendering for the scene change."));
  return m_iconsPaused;
}

bool IoCmd::isSceneTransitionInProgress() { return activeSceneTransition != nullptr; }

static bool saveSceneIfNeededImpl(QString msg,
                                 const std::function<void()> &beforeClear,
                                 IoCmd::SceneTransitionGuard &transition,
                                 bool clearAfterSave = true) {
  if (!transition.isAdmitted()) return false;
  TApp *app = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();
  const auto scenePin = app->getCurrentScene()->retainScene();

  if (app->getCurrentScene()->getDirtyFlag()) {
    QString question;
    question = UiTranslations::text(QObject::tr(
                   "%1: the current scene has been modified.\n"
                   "What would you like to do?"))
                   .arg(msg);
    int ret = DVGui::MsgBox(
        question, QObject::tr("Save All"), QObject::tr("Save Scene Only"),
        QObject::tr("Discard Changes"), QObject::tr("Cancel"), 0);
    if (app->getCurrentScene()->getScene() != scene) return false;
    if (ret == 0 || ret == 4) {
      // cancel (or closed message box window)
      return false;
    } else if (ret == 1) {
      // save all
      if (!IoCmd::saveAll()) return false;
    } else if (ret == 2) {
      // save
      if (!IoCmd::saveScene()) return false;
    } else if (ret == 3) {
    }
  }

  if (app->getCurrentScene()->getScene() != scene) return false;
  if (scene) {
    QStringList dirtyResources;
    {
      SceneResources resources(scene, 0);
      resources.getDirtyResources(dirtyResources);
    }
    if (FullColorPalette::instance()->getDirtyFlag()) {
      dirtyResources << QStringLiteral("Raster Drawing Palette.tpl");
      dirtyResources.removeDuplicates();
    }

    if (!dirtyResources.empty()) {
      // show up to 5 items
      int extraCount = dirtyResources.count() - 5;
      if (extraCount > 0) {
        dirtyResources = dirtyResources.mid(0, 5);
        dirtyResources.append(
            UiTranslations::text(QObject::tr("and %1 more item(s).")).arg(extraCount));
      }

      QString question;

      question = msg + ":" +
                 QObject::tr(" The following file(s) have been modified.\n\n");

      question += "  " + dirtyResources.join("\n  ");

      question += "\n" + QObject::tr("\nWhat would you like to do? ");

      int ret =
          DVGui::MsgBox(question, QObject::tr("Save Changes"),
                        msg + QObject::tr(" Anyway"), QObject::tr("Cancel"), 0);
      if (app->getCurrentScene()->getScene() != scene) return false;
      if (ret == 0 || ret == 3) {
        // cancel (or closed message box window)
        return false;
      } else if (ret == 1) {
        // save non scene files
        if (!IoCmd::saveNonSceneFiles()) return false;
      } else if (ret == 2) {
        // do nothing and continue
      }
    }

    if (!clearAfterSave) return app->getCurrentScene()->getScene() == scene;

    // A resource prompt can dispatch another scene command. Never clear a
    // replacement that the user did not review in this operation.
    if (app->getCurrentScene()->getScene() != scene) return false;
    if (beforeClear) {
      beforeClear();
      // Shutdown is terminal once accepted. A direct low-level replacement is
      // retained safely, but the unreviewed replacement must remain untouched.
      if (app->getCurrentScene()->getScene() != scene) return true;
    } else {
      if (!transition.pauseIcons()) return false;
      if (app->getCurrentScene()->getScene() != scene) return false;
    }

    RenderingSuspender suspender;

    TFilePath scenePath(scene->getScenePath());
    scene->clear();  // note: this (possibly) removes the "untitled" folder
    app->getCurrentScene()->notifyCastChange();
    // Si deve notificare anche il cambiamento che ha subito l'xsheet.
    app->getCurrentXsheet()->notifyXsheetSwitched();
    FileBrowser::refreshFolder(scenePath.getParentDir());
  }
  app->getCurrentScene()->setDirtyFlag(false);
  return true;
}

bool IoCmd::saveSceneIfNeeded(QString msg,
                             const std::function<void()> &beforeClear) {
  SceneTransitionGuard transition;
  if (!transition.isAdmitted()) return false;
  return saveSceneIfNeededImpl(msg, beforeClear, transition);
}

//===========================================================================
// IoCmd::newScene()
//---------------------------------------------------------------------------

static void newSceneImpl(IoCmd::SceneTransitionGuard &transition) {
  RenderingSuspender suspender;
  TApp *app        = TApp::instance();
  double cameraDpi = 120;  // used to be 64 and 53.33333

  if (!saveSceneIfNeededImpl(QApplication::tr("New Scene"), {}, transition)) return;
  if (!transition.pauseIcons()) return;

  // temporary clear the current level to prevent UI to access deleted level
  // while switching scenes
  app->getCurrentLevel()->setLevel(nullptr);

  // An empty raster column can have a palette without a current level.
  app->getPaletteController()->getCurrentLevelPalette()->setPalette(nullptr);

  IconGenerator::instance()->clearRequests();
  IconGenerator::instance()->clearSceneIcons();
  ImageManager::instance()->clear();
  FullColorPalette::instance()->clear();

  CacheFxCommand::instance()->onNewScene();
  CacheFxCommand::instance()->onSceneLoaded();

#ifdef USE_SQLITE_HDPOOL
  // INTERMEDIATE CACHE RESULTS MANAGEMENT: Clear all resources not accessed in
  // the last 2 sessions
  TCacheResourcePool::instance()->clearAccessedAfterSessions(
      1);  // 0 would be after this session
#endif

  ToonzScene *scene = new ToonzScene();
  TImageStyle::setCurrentScene(scene);

  TCamera *camera = scene->getCurrentCamera();
  TDimension res(1920, 1080);
  // TDimension res(768, 576);
  camera->setRes(res);
  camera->setSize(
      TDimensionD((double)res.lx / cameraDpi, (double)res.ly / cameraDpi));
  scene->getProperties()->setBgColor(TPixel32::White);
  TProjectManager::instance()->initializeScene(scene);
  if (Preferences::instance()->getPixelsOnly()) {
    TCamera *updateCamera = scene->getCurrentCamera();
    TDimension updateRes  = updateCamera->getRes();
    updateCamera->setSize(TDimensionD((double)updateRes.lx / cameraDpi,
                                      (double)updateRes.ly / cameraDpi));
  }
  // Must set current scene after initializeScene!!
  app->getCurrentScene()->setScene(scene);

  TFilePath scenePath = scene->getScenePath();
  DvDirModel::instance()->refreshFolder(scenePath.getParentDir());

  Previewer::clearAll();
  PreviewFxManager::instance()->reset();

  app->getCurrentScene()->notifyNameSceneChange();
  IconGenerator::instance()->invalidateSceneIcon();
  ToolHandle *toolH = TApp::instance()->getCurrentTool();
  if (toolH && toolH->getTool()) toolH->getTool()->reset();

  const QByteArray defaultNewSceneTool =
      Preferences::instance()->getDefaultNewSceneTool().toLatin1();
  if (CommandManager::instance()->getAction(defaultNewSceneTool.constData()))
    CommandManager::instance()->execute(defaultNewSceneTool.constData());
  else
    CommandManager::instance()->execute(T_Hand);

  CommandManager::instance()->enable(MI_SaveSubxsheetAs, false);

  app->getCurrentScene()->notifySceneChanged();
  app->getCurrentScene()->setDirtyFlag(false);
  app->getCurrentObject()->setIsSpline(false);
  app->getCurrentColumn()->setColumnIndex(0);

  CleanupParameters *cp = scene->getProperties()->getCleanupParameters();
  CleanupParameters::GlobalParameters.assign(cp);
  // CleanupSettingsModel::onSceneSwitched()

  // updateCleanupSettingsPopup();

  CleanupPreviewCheck::instance()->setIsEnabled(false);
  CameraTestCheck::instance()->setIsEnabled(false);
  SetScanCropboxCheck::instance()->setIsEnabled(false);

  if (!TApp::instance()->isApplicationStarting())
    QApplication::clipboard()->clear();
  TSelection::setCurrent(nullptr);
  TUndoManager::manager()->reset();

  bool exist = TSystem::doesExistFileOrLevel(
      scene->decodeFilePath(scene->getScenePath()));
  QAction *act = CommandManager::instance()->getAction(MI_RevertScene);
  if (act) act->setEnabled(exist);
}

void IoCmd::newScene() {
  SceneTransitionGuard transition;
  if (!transition.isAdmitted()) return;
  newSceneImpl(transition);
}

//===========================================================================
// IoCmd::saveScene(scenePath, flags)
//---------------------------------------------------------------------------

namespace {
IoCmd::TransitionChoices activeChoices;
IoCmd::ScopedTransitionChoices* activeScope = nullptr;
}  // namespace

const IoCmd::TransitionChoices& IoCmd::currentTransitionChoices() {
  return activeChoices;
}

bool IoCmd::transitionQuiet() {
  return activeChoices.warnings == TransitionChoices::Refuse;
}

void IoCmd::transitionStopped(const QString& reason) {
  if (activeScope && activeScope->m_reason.isEmpty())
    activeScope->m_reason = reason;
}

IoCmd::ScopedTransitionChoices::ScopedTransitionChoices(
    const TransitionChoices& choices)
    : m_previous(activeChoices), m_outer(activeScope) {
  activeChoices = choices;
  activeScope   = this;
}

IoCmd::ScopedTransitionChoices::~ScopedTransitionChoices() {
  activeChoices = m_previous;
  activeScope   = m_outer;
}

bool IoCmd::saveScene(const TFilePath &path, int flags) {
  bool overwrite     = (flags & SILENTLY_OVERWRITE) != 0;
  bool saveSubxsheet = (flags & SAVE_SUBXSHEET) != 0;
  bool isAutosave    = (flags & AUTO_SAVE) != 0;
  const bool quiet   = isAutosave || transitionQuiet();
  TApp *app          = TApp::instance();

  assert(!path.isEmpty());
  TFilePath scenePath = path;
  if (scenePath.getType() == "") scenePath = scenePath.withType("tnz");
  if (scenePath.getType() != "tnz") {
    if (!quiet)
      error(UiTranslations::text(QObject::tr("%1 has an invalid file extension."))
                .arg(toQString(path)));
    transitionStopped("invalid_extension");
    return false;
  }
  TFileStatus dirStatus(scenePath.getParentDir());
  if (!(dirStatus.doesExist() && dirStatus.isWritable())) {
    if (!quiet)
      error(UiTranslations::text(QObject::tr("%1 is an invalid path."))
                .arg(toQString(scenePath.getParentDir())));
    transitionStopped("folder_not_writable");
    return false;
  }

  // Autosave must not enter a modal decision state. Broken-expression
  // references are still reported when the user explicitly saves.
  if (!isAutosave &&
      !ExpressionReferenceManager::instance()->askIfParamIsIgnoredOnSave(
          saveSubxsheet))
    return false;

  if (!overwrite && TFileStatus(scenePath).doesExist() &&
      currentTransitionChoices().overwrite == TransitionChoices::Refuse) {
    transitionStopped("already_exists");
    return false;
  }
  if (!overwrite && TFileStatus(scenePath).doesExist()) {
    QString question;
    question = UiTranslations::text(QObject::tr(
                   "The scene %1 already exists.\nDo you want to overwrite it?"))
                   .arg(QString::fromStdString(scenePath.getName()));

    int ret = DVGui::MsgBox(question, QObject::tr("Overwrite"),
                            QObject::tr("Cancel"), 0);
    if (ret == 2 || ret == 0) return false;
  }

  ToonzScene *scene = TApp::instance()->getCurrentScene()->getScene();

  TXsheet *xsheet = 0;
  if (saveSubxsheet) xsheet = TApp::instance()->getCurrentXsheet()->getXsheet();

  SaveInProgressGuard saveGuard;
  if (!saveGuard.acquired()) return false;

  // Automatically remove unused levels. A non-interactive save (live
  // automation) only saves: the removal is an edit with its own undo entry.
  if (!saveSubxsheet && !isAutosave && !transitionQuiet() &&
      Preferences::instance()->isAutoRemoveUnusedLevelsEnabled()) {
    if (LevelCmd::removeUnusedLevelsFromCast(false) && !quiet)
      DVGui::info(
          QObject::tr("Removed unused levels from the scene cast. (This "
                      "behavior can be disabled in Preferences.)"));
  }

  // If the scene will be saved in the different folder, check out the scene
  // cast.
  // if the cast contains the level specified with $scenefolder alias,
  // open a warning popup notifying that such level will lose link.

  // in case of saving subxsheet, the current scene will not be switched to the
  // saved one
  // so the level paths are needed to be reverted after saving
  QHash<TXshLevel *, TFilePath> orgLevelPaths;
  auto revertOrgLevelPaths = [&] {
    QHash<TXshLevel *, TFilePath>::const_iterator i =
        orgLevelPaths.constBegin();
    while (i != orgLevelPaths.constEnd()) {
      if (TXshSimpleLevel *sil = i.key()->getSimpleLevel())
        sil->setPath(i.value(), true);
      else if (TXshPaletteLevel *pal = i.key()->getPaletteLevel())
        pal->setPath(i.value());
      else if (TXshSoundLevel *sol = i.key()->getSoundLevel())
        sol->setPath(i.value());
      ++i;
    }
  };

  if (!overwrite) {
    bool ret = takeCareSceneFolderItemsOnSaveSceneAs(scene, scenePath, xsheet,
                                                     orgLevelPaths);
    if (!ret) {
      revertOrgLevelPaths();
      return false;
    }
  }

  TFilePath oldFullPath = scene->decodeFilePath(scene->getScenePath());
  TFilePath newFullPath = scene->decodeFilePath(scenePath);

  if (!isAutosave) QApplication::setOverrideCursor(Qt::WaitCursor);
  if (app->getCurrentScene()->getDirtyFlag())
    scene->getContentHistory(true)->modifiedNow();

  if (oldFullPath != newFullPath) {
    IconGenerator::instance()->clearRequests();
    IconGenerator::instance()->clearSceneIcons();

#ifdef USE_SQLITE_HDPOOL
    // Open the new cache resources HD pool
    TCacheResourcePool::instance()->setPath(
        QString::fromStdWString(
            ToonzFolder::getCacheRootFolder().getWideString()),
        QString::fromStdWString(scene->getProject()->getName().getWideName()),
        QString::fromStdWString(scene->getSceneName()));
#endif
  }

  // Don't store current cleanup parameters to scene's parameters' cache if
  // autosave (would save to scene file) .
  CleanupParameters *cp = scene->getProperties()->getCleanupParameters();
  CleanupParameters keepCP(*cp);
  if (!isAutosave) {
    // In case of a .cln file be loaded into GlobalParemeters,
    // we should also write these info into .tnz (scene file)
    cp->assign(&CleanupParameters::GlobalParameters, false);
  }

  TOutputProperties *checkProperties[] = {
      scene->getProperties()->getOutputProperties(),
      scene->getProperties()->getPreviewProperties()};
  for (TOutputProperties *properties : checkProperties)
    captureActiveRenderChecks(scene, properties);

  // A saved sub-xsheet becomes a new root, so its selected column no longer
  // needs the ancestor path. Preserve the live scene's full path afterwards.
  const TRenderSettings originalCheckSettings[] = {
      checkProperties[0]->getRenderSettings(),
      checkProperties[1]->getRenderSettings()};
  if (saveSubxsheet) {
    for (TOutputProperties *properties : checkProperties) {
      TRenderSettings settings     = properties->getRenderSettings();
      std::vector<int> &columnPath = settings.m_activeChecks.m_columnPath;
      if (!columnPath.empty()) columnPath = {columnPath.back()};
      properties->setRenderSettings(settings);
    }
  }
  auto restoreCheckPaths = [&] {
    if (!saveSubxsheet) return;
    for (int i = 0; i < 2; ++i)
      checkProperties[i]->setRenderSettings(originalCheckSettings[i]);
  };

  bool saveSucceeded = true;
  try {
    scene->save(scenePath, xsheet, !isAutosave);
    restoreCheckPaths();
  } catch (const TSystemException &se) {
    restoreCheckPaths();
    if (!quiet) DVGui::warning(QString::fromStdWString(se.getMessage()));
    transitionStopped("save_failed");
    saveSucceeded = false;
  } catch (...) {
    restoreCheckPaths();
    if (!quiet)
      DVGui::error(UiTranslations::text(QObject::tr("Couldn't save %1")).arg(toQString(scenePath)));
    transitionStopped("save_failed");
    saveSucceeded = false;
  }

  if (!isAutosave) {
    // Restore the cleanup settings without replacing the palette object.
    // Palette handles keep raw pointers to it, and resetting the cleanup handle
    // here would also make the cleanup palette current.
    cp->assign(&keepCP, false);
  }

  // in case of saving subxsheet, revert the level paths after saving
  revertOrgLevelPaths();

  if (!saveSucceeded) {
    if (!isAutosave) QApplication::restoreOverrideCursor();
    return false;
  }

  if (!overwrite && !saveSubxsheet)
    app->getCurrentScene()->notifyNameSceneChange();
  FileBrowser::refreshFolder(scenePath.getParentDir());
  IconGenerator::instance()->invalidate(scenePath);

  // Le seguenti notifiche non cambiano il dirty flag del livello o della
  // paletta
  // ma sono necessarie per aggiornare le titlebar dei pannelli.
  app->getCurrentLevel()->notifyLevelTitleChange();
  app->getCurrentPalette()->notifyPaletteTitleChanged();

  // Exporting a child does not save the parent scene or its other xsheets.
  if (!saveSubxsheet) app->getCurrentScene()->setDirtyFlag(false);

  History::instance()->addItem(scenePath);
  RecentFiles::instance()->addFilePath(
      toQString(scenePath), RecentFiles::Scene,
      QString::fromStdString(app->getCurrentScene()
                                 ->getScene()
                                 ->getProject()
                                 ->getName()
                                 .getName()));

  if (!isAutosave) QApplication::restoreOverrideCursor();

  bool exist = TSystem::doesExistFileOrLevel(
      scene->decodeFilePath(scene->getScenePath()));
  QAction *act = CommandManager::instance()->getAction(MI_RevertScene);
  if (act) act->setEnabled(exist);

  return true;
}

//===========================================================================
// IoCmd::saveScene()
//---------------------------------------------------------------------------

bool IoCmd::saveScene(int flags) {
  TSelection *oldSelection =
      TApp::instance()->getCurrentSelection()->getSelection();
  ToonzScene *scene = TApp::instance()->getCurrentScene()->getScene();
  if (scene->isUntitled()) {
    if (flags & AUTO_SAVE) return false;
    if (transitionQuiet()) {
      transitionStopped("untitled");
      return false;
    }

    static SaveSceneAsPopup *popup = 0;
    if (!popup) popup = new SaveSceneAsPopup();
    int ret = popup->exec();
    if (ret == QDialog::Accepted) {
      TApp::instance()->getCurrentScene()->setDirtyFlag(false);
      scene->setTitled();
      return true;
    } else {
      TApp::instance()->getCurrentSelection()->setSelection(oldSelection);
      return false;
    }
  } else {
    TFilePath fp = scene->getScenePath();
    // salva la scena con il nome fp. se fp esiste gia' lo sovrascrive
    // NOTE: saveScene already check saveInProgress
    return saveScene(fp, SILENTLY_OVERWRITE | flags);
  }
}

//===========================================================================
// IoCmd::saveLevel(levelPath)
//---------------------------------------------------------------------------

bool IoCmd::saveLevel(const TFilePath &path) {
  assert(!path.isEmpty());

  TApp *app = TApp::instance();
  TXshSimpleLevel *sl =
      dynamic_cast<TXshSimpleLevel *>(app->getCurrentLevel()->getLevel());
  if (!sl) return false;
  std::string ext    = sl->getPath().getType();
  std::string dotts  = sl->getPath().getDots();
  TFilePath realPath = path;
  if (realPath.getType() == "")
    realPath = TFilePath(realPath.getWideString() + ::to_wstring(dotts + ext));

  bool ret = saveLevel(realPath, sl, false);
  if (!ret) {  // save level failed
    return false;
  }

  RecentFiles::instance()->addFilePath(toQString(realPath), RecentFiles::Level);

  TApp::instance()
      ->getPaletteController()
      ->getCurrentLevelPalette()
      ->notifyPaletteSwitched();
  return true;
}

//===========================================================================
// IoCmd::saveLevel()
//---------------------------------------------------------------------------

bool IoCmd::saveLevel() {
  TApp *app = TApp::instance();
  TXshSimpleLevel *sl =
      dynamic_cast<TXshSimpleLevel *>(app->getCurrentLevel()->getLevel());
  if (!sl) return false;
  if (sl->getPath() == TFilePath()) return false;
  TFilePath path =
      app->getCurrentScene()->getScene()->decodeFilePath(sl->getPath());
  if (path == TFilePath()) return false;
  if (path.getWideString()[0] == L'+') return false;
  if (!path.isAbsolute()) return false;

  if (!saveLevel(path, sl, true)) return false;

  sl->setDirtyFlag(false);
  // for update title bar
  app->getCurrentLevel()->notifyLevelChange();
  return true;
}

//===========================================================================
// IoCmd::saveLevel(levelPath, simpleLevel, overwrite)
//---------------------------------------------------------------------------

bool IoCmd::saveLevel(const TFilePath &fp, TXshSimpleLevel *sl,
                      bool overwrite) {
  assert(sl);
  bool fileDoesExist = TSystem::doesExistFileOrLevel(fp);
  if (!overwrite && fileDoesExist) {
    QString question;
    question = UiTranslations::text(QObject::tr(
                   "The level %1 already exists.\nDo you want to overwrite it?"))
                   .arg(toQString(fp));
    int ret = DVGui::MsgBox(question, QObject::tr("Overwrite"),
                            QObject::tr("Cancel"), 0);
    if (ret == 2 || ret == 0) return false;
  }

  bool overwritePalette = false;
  // Confirmation of Overwrite palette
  // open dialog IF  1) the level is dirty, and 2) confirmation of overwrite
  // palette haven't been asked
  // for PLI file, do nothing
  if (sl->getPalette() && sl->getPalette()->getAskOverwriteFlag() &&
      sl->getPath().getType() != "pli") {
    /*-- ファイルが存在しない場合はパレットも必ず保存する --*/
    if (!fileDoesExist)
      overwritePalette = true;
    else {
      QString question;
      question =
          "Palette " +
          QString::fromStdWString(sl->getPalette()->getPaletteName()) +
          ".tpl has been modified. Do you want to overwrite palette as well ?";
      int ret =
          DVGui::MsgBox(question, QObject::tr("Overwrite Palette") /*ret = 1*/,
                        QObject::tr("Don't Overwrite Palette") /*ret = 2*/, 0);
      if (ret == 1) overwritePalette = true;
    }
  }

  QApplication::setOverrideCursor(Qt::WaitCursor);
  try {
    sl->save(fp, TFilePath(), overwritePalette);
  } catch (TSystemException se) {
    QApplication::restoreOverrideCursor();
    DVGui::warning(QString::fromStdWString(se.getMessage()));
    return false;
  } catch (...) {
    QApplication::restoreOverrideCursor();
    DVGui::error(UiTranslations::text(QObject::tr("Couldn't save %1")).arg(toQString(fp)));
    return false;
  }
  IconGenerator::instance()->invalidate(fp);
  FileBrowser::refreshFolder(fp.getParentDir());
  History::instance()->addItem(fp);

  if (sl->getPalette()) {
    if (overwritePalette || sl->getPath().getType() == "pli")
      sl->getPalette()->setDirtyFlag(false);
    else  // ask only once for save palette
      sl->getPalette()->setAskOverwriteFlag(false);
  }

  RecentFiles::instance()->addFilePath(toQString(fp), RecentFiles::Level);
  QApplication::restoreOverrideCursor();
  TApp::instance()->getCurrentLevel()->notifyLevelTitleChange();
  TApp::instance()
      ->getPaletteController()
      ->getCurrentLevelPalette()
      ->notifyPaletteTitleChanged();
  return true;
}

//===========================================================================
// IoCmd::saveLevel(simpleLevel)
//---------------------------------------------------------------------------

bool IoCmd::saveLevel(TXshSimpleLevel *sl) {
  return saveLevel(sl->getPath(), sl, true);
}

namespace {

void listDifferentActionFiles(const ToonzScene &scene, const TXsheet &xsheet,
                              const QString &sheetName, QStringList &files) {
  for (int i = 0; i < xsheet.getColumnCount(); ++i) {
    auto *column      = xsheet.getColumn(i);
    auto *levelColumn = column ? column->getLevelColumn() : nullptr;
    if (!levelColumn) continue;

    const auto describe = [&](const TFilePath &path) {
      const QString file = path.isEmpty()
                               ? QObject::tr("(No Action file selected)")
                               : scene.decodeFilePath(path).getQString();
      files << QObject::tr("%1, column %2 — %3")
                   .arg(sheetName)
                   .arg(i + 1)
                   .arg(file);
    };
    const auto am = levelColumn->getAMAction();
    if (amActionFileDiffers(scene, am)) describe(am.path);
    const auto vector = levelColumn->getVectorAction();
    if (vectorActionFileDiffers(scene, vector)) describe(vector.path);
  }
}

bool confirmSaveAllWithDifferentActionFiles(ToonzScene *scene,
                                            QWidget *parent) {
  if (!scene) return true;
  // Hold off autosave while the user is deciding whether to save.
  SaveInProgressGuard guard;
  if (!guard.acquired()) return false;

  QStringList files;
  listDifferentActionFiles(*scene, *scene->getTopXsheet(),
                           QObject::tr("Top Xsheet"), files);
  auto *levels = scene->getLevelSet();
  for (int i = 0; i < levels->getLevelCount(); ++i) {
    auto *child = levels->getLevel(i)->getChildLevel();
    if (child && child->getXsheet())
      listDifferentActionFiles(*scene, *child->getXsheet(),
                               QString::fromStdWString(child->getName()),
                               files);
  }
  if (files.isEmpty()) return true;

  QMessageBox notice(QMessageBox::Warning, QObject::tr("Save All"),
                     QObject::tr("Some external Action files differ from the "
                                 "Actions attached to this scene."),
                     QMessageBox::Cancel, parent);
  notice.setTextFormat(Qt::PlainText);
  notice.setInformativeText(
      QObject::tr("Save All keeps the current Action keys in the scene. "
                  "Use Action → Save Action… to update a reusable file."));
  notice.setDetailedText(files.join('\n'));
  auto *save = notice.addButton(QObject::tr("Save Scene and Levels"),
                                QMessageBox::AcceptRole);
  notice.setDefaultButton(save);
  notice.exec();
  return notice.clickedButton() == save;
}

}  // namespace

//===========================================================================
// IoCmd::saveAll()
//---------------------------------------------------------------------------

bool IoCmd::saveAll(int flags) {
  // try to save as much as possible
  // if anything is wrong, return false

  bool isAutosave     = (flags & AUTO_SAVE) != 0;
  auto *app           = TApp::instance();
  QMainWindow *parent = app->getMainWindow();
  if (!isAutosave && !confirmSaveAllWithDifferentActionFiles(
                         app->getCurrentScene()->getScene(), parent))
    return false;

  QLabel *Label       = nullptr;
  if (!isAutosave) {
    Label = new QLabel("Saving...", parent);
    Label->setStyleSheet(
        "font-size: 20px;"
        "background-color: black; color: white; "
        "font-weight: bold; padding: 5px;");
    Label->adjustSize();
    QPoint pos = parent->rect().bottomRight();
    Label->move(pos.x() - Label->width() - 40,
                pos.y() - Label->height() - 30);
    Label->show();
  }

  bool sceneSaved     = saveScene(flags);
  bool resourcesSaved = saveNonSceneFiles(flags);
  bool result         = sceneSaved && resourcesSaved;

  if (Label) {
    if (result) {
      Label->setText("Saved All");
      Label->setStyleSheet(
          "font-size: 20px;"
          "background-color: black; color: green; "
          "font-weight: bold; padding: 5px;");
    } else {
      Label->setText("Save All Failed");
      Label->setStyleSheet(
          "font-size: 20px;"
          "background-color: black; color: red; "
          "font-weight: bold; padding: 5px;");
    }
    Label->adjustSize();
    QTimer::singleShot(2500, Label, &QLabel::deleteLater);
  }
  return result;
}

//===========================================================================
// IoCmd::saveNonSceneFiles()
//---------------------------------------------------------------------------
// This command should not change any content in scene!
bool IoCmd::saveNonSceneFiles(int flags) {
  // try to save non scene files

  bool isAutosave   = (flags & AUTO_SAVE) != 0;
  TApp *app         = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();
  SceneResources resources(scene, 0);
  SaveInProgressGuard saveGuard;
  if (!saveGuard.acquired()) {
    app->getCurrentScene()->setDirtyFlag(true);
    return false;
  }

  const bool quiet = isAutosave || transitionQuiet();
  bool result      = false;
  try {
    result = resources.save(scene->getScenePath(), !quiet);
    if (result) resources.updatePaths();
    FullColorPalette::instance()->savePalette(scene);
  } catch (...) {
    result = false;
    if (!quiet) DVGui::error(QObject::tr("Couldn't save all scene resources."));
  }
  if (!result) transitionStopped("resources_failed");

  if (!result) app->getCurrentScene()->setDirtyFlag(true);

  // for update title bar
  app->getCurrentLevel()->notifyLevelTitleChange();
  app->getCurrentPalette()->notifyPaletteTitleChanged();
  return result;
}

//===========================================================================
// IoCmd::saveSound(soundPath, soundColumn, overwrite)
//---------------------------------------------------------------------------

bool IoCmd::saveSound(const TFilePath &fp, TXshSoundLevel *sl, bool overwrite) {
  if (!overwrite && TSystem::doesExistFileOrLevel(fp)) {
    QString question;
    question =
        UiTranslations::text(QObject::tr(
            "The soundtrack %1 already exists.\nDo you want to overwrite it?"))
            .arg(toQString(fp));
    int ret = DVGui::MsgBox(question, QObject::tr("Overwrite"),
                            QObject::tr("Cancel"), 0);
    if (ret == 2 || ret == 0) return false;
  }
  try {
    sl->save(fp);
  } catch (...) {
    DVGui::error(UiTranslations::text(QObject::tr("Couldn't save %1")).arg(toQString(fp)));
    return false;
  }
  QApplication::setOverrideCursor(Qt::WaitCursor);
  FileBrowser::refreshFolder(fp.getParentDir());
  History::instance()->addItem(fp);
  QApplication::restoreOverrideCursor();
  return true;
}

//===========================================================================
// IoCmd::saveSound(soundColumn)
//---------------------------------------------------------------------------

bool IoCmd::saveSound(TXshSoundLevel *sl) {
  return saveSound(sl->getPath(), sl, true);
}

//=========================================================================
// IoCmd::loadScene(scene, scenePath, import)
//---------------------------------------------------------------------------

bool IoCmd::loadScene(ToonzScene &scene, const TFilePath &scenePath,
                      bool import) {
  if (!TSystem::doesExistFileOrLevel(scenePath)) return false;
  scene.load(scenePath);
  // import if needed
  auto currentProject = TProjectManager::instance()->getCurrentProject();
  if (!scene.getProject()) return false;
  if (scene.getProject()->getProjectPath() !=
      currentProject->getProjectPath()) {
    ResourceImportDialog resourceLoader;
    // resourceLoader.setImportEnabled(true);
    ResourceImporter importer(&scene, currentProject, resourceLoader);
    SceneResources resources(&scene, scene.getXsheet());
    resources.accept(&importer);
    scene.setScenePath(importer.getImportedScenePath());
    scene.setProject(currentProject);
  }
  return true;
}

//===========================================================================
// IoCmd::loadScene(scenePath)
//---------------------------------------------------------------------------

bool IoCmd::loadScene(const TFilePath &path, bool updateRecentFile,
                      bool checkSaveOldScene) {
  SceneTransitionGuard transition;
  if (!transition.isAdmitted()) return false;
  RenderingSuspender suspender;

  // - Check if old Scene saved
  if (checkSaveOldScene)
    if (!saveSceneIfNeededImpl(QApplication::tr("Load Scene"), {}, transition)) return false;

  // - Check if the scenePath is valid
  assert(!path.isEmpty());
  TFilePath scenePath = path;
  bool isXdts         = scenePath.getType() == "xdts";
  bool isSxf          = scenePath.getType() == "sxf";
  if (scenePath.getType() == "") scenePath = scenePath.withType("tnz");
  if (scenePath.getType() != "tnz" && !isXdts && !isSxf) {
    QString msg;
    msg = UiTranslations::text(QObject::tr("File %1 doesn't look like a TOONZ Scene"))
              .arg(QString::fromStdWString(scenePath.getWideString()));
    if (!transitionQuiet()) DVGui::error(msg);
    transitionStopped("not_a_scene");
    return false;
  }
  if (!TSystem::doesExistFileOrLevel(scenePath)) {
    transitionStopped("missing");
    return false;
  }

  // - Check if a .tmp file exists
  TFilePath scenePathTemp(scenePath.getWideString() +
                          QString(".tmp").toStdWString());
  if (TSystem::doesExistFileOrLevel(scenePathTemp) && transitionQuiet()) {
    // The person decides whether to salvage the interrupted save.
    transitionStopped("interrupted_save");
    return false;
  }
  if (TSystem::doesExistFileOrLevel(scenePathTemp)) {
    QString question =
        UiTranslations::text(QObject::tr(
            "A prior save of Scene '%1' was critically interrupted. \n\
\nA partial save file was generated and changes may be manually salvaged from '%2'.\n\
\nDo you wish to continue loading the last good save or stop and try to salvage the prior save?"))
            .arg(QString::fromStdWString(scenePath.getWideString()))
            .arg(QString::fromStdWString(scenePathTemp.getWideString()));
    QString continueAnswer = QObject::tr("Continue");
    QString cancelAnswer   = QObject::tr("Cancel");
    int ret = DVGui::MsgBox(question, continueAnswer, cancelAnswer, 0);
    if (ret == 2)
      return false;
    else
      TSystem::removeFileOrLevel(scenePathTemp);
  }

  // - Try find the project of the scene if scenes.xml exist
  // if the .xml doesn't exist, load scene as standalone scene
  // belongs to sandbox project
  TProjectManager *pm = TProjectManager::instance();
  auto sceneProject   = pm->loadSceneProject(scenePath);
  if (!sceneProject) {
    QString msg;
    msg = UiTranslations::text(QObject::tr(
              "It is not possible to load the scene %1 because it does not "
              "belong to any project.\n"
              "Please delete scenes.xml if this scene dones't belong to any "
              "project."))
              .arg(QString::fromStdWString(scenePath.getWideString()));
    if (!transitionQuiet()) DVGui::warning(msg);
  }
  const TransitionChoices::Choice projectChoice =
      currentTransitionChoices().project;
  if (sceneProject && !sceneProject->isCurrent() &&
      projectChoice != TransitionChoices::Ask) {
    if (projectChoice == TransitionChoices::Refuse) {
      transitionStopped("other_project");
      return false;
    }
    pm->setCurrentProjectPath(sceneProject->getProjectPath());
  }
  if (sceneProject && !sceneProject->isCurrent()) {
    QString sceneProjectName =
        QString::fromStdWString(sceneProject->getName().getWideString());

    QString question =
        UiTranslations::text(QObject::tr(
            "The Scene '%1' belongs to project '%2'.\nWhat do you want to do?"))
            .arg(QString::fromStdWString(scenePath.getWideString()))
            .arg(sceneProjectName);
    QString importAnswer        = QObject::tr("Import Scene");
    QString switchProjectAnswer = QObject::tr("Change Project");
    QString cancelAnswer        = QObject::tr("Cancel");
    int ret = DVGui::MsgBox(question, importAnswer, switchProjectAnswer,
                            cancelAnswer, 0);
    if (ret == 3 || ret == 0) {
      newSceneImpl(transition);
      return false;
    }
    if (ret == 2) pm->setCurrentProjectPath(sceneProject->getProjectPath());
    // else importScene = true;
    // Import Scene Later because of difference of currentProject and
    // sceneProject
  }

  // Keep admission closed through unchecked loads and all subsequent scene,
  // cache and selection updates, including progress-dialog event service.
  if (!transition.pauseIcons()) return false;

  // - Start to load scene
  QApplication::setOverrideCursor(Qt::WaitCursor);

  TApp *app = TApp::instance();
  // temporary clear the current level to prevent UI to access deleted level
  // while switching scenes
  app->getCurrentLevel()->setLevel(nullptr);

  app->getPaletteController()->getCurrentLevelPalette()->setPalette(nullptr);

  TUndoManager::manager()->reset();
  IconGenerator::instance()->clearRequests();
  IconGenerator::instance()->clearSceneIcons();
  ImageManager::instance()->clear();

  FullColorPalette::instance()->clear();

  CacheFxCommand::instance()->onNewScene();

#ifdef USE_SQLITE_HDPOOL
  // INTERMEDIATE CACHE RESULTS MANAGEMENT: Clear all resources not accessed in
  // the last 2 sessions
  TCacheResourcePool::instance()->clearAccessedAfterSessions(
      1);  // 0 would be after this session
#endif

  ToonzScene *scene = new ToonzScene();
  TImageStyle::setCurrentScene(scene);
  printf("%s:%s Progressing:\n", __FILE__, __FUNCTION__);
  try {
    if (isXdts)
      XdtsIo::loadXdtsScene(scene, scenePath);
    else if (isSxf)
      SxfIo::loadSxfScene(scene, scenePath);
    else
      /*-- プログレス表示を行いながらLoad --*/
      scene->load(scenePath);
    // import if needed
    auto currentProject = TProjectManager::instance()->getCurrentProject();
    if (!scene->getProject() || scene->getProject()->getProjectPath() !=
                                    currentProject->getProjectPath()) {
      ResourceImportDialog resourceLoader;
      // resourceLoader.setImportEnabled(true);
      ResourceImporter importer(scene, currentProject, resourceLoader);
      SceneResources resources(scene, scene->getXsheet());
      resources.accept(&importer);
      scene->setScenePath(importer.getImportedScenePath());
      scene->setProject(currentProject);
    }
    VersionControlManager::instance()->setFrameRange(scene->getLevelSet());
  } catch (TException &e) {
    printf("%s:%s TException ...:\n", __FILE__, __FUNCTION__);

    QString detailMsg = QString::fromStdWString(e.getMessage());

    QString msg =
        UiTranslations::text(QObject::tr("There were problems loading the scene %1.\nDetails:\n\n%2"))
            .arg(QString::fromStdWString(scenePath.getWideString()))
            .arg(detailMsg);

    if (!transitionQuiet()) DVGui::warning(msg);
    transitionStopped("load_problems");
  } catch (...) {
    printf("%s:%s Exception ...:\n", __FILE__, __FUNCTION__);
    QString msg;
    msg = UiTranslations::text(QObject::tr(
              "There were problems loading the scene %1.\n Some files may be "
              "missing."))
              .arg(QString::fromStdWString(scenePath.getWideString()));
    if (!transitionQuiet()) DVGui::warning(msg);
    transitionStopped("load_problems");
  }
  printf("%s:%s end load:\n", __FILE__, __FUNCTION__);
  auto project = scene->getProject();
  if (!project) {
    project = std::make_shared<TProject>();
    project->setFolder("project", scenePath);
    scene->setProject(project);
  }
  app->getCurrentScene()->setScene(scene);
  app->getCurrentScene()->notifyNameSceneChange();
  app->getCurrentFrame()->setFrame(0);
  app->getCurrentColumn()->setColumnIndex(0);

  app->getCurrentXsheet()->notifyXsheetSoundChanged();
  app->getCurrentObject()->setIsSpline(false);

  Previewer::clearAll();
  PreviewFxManager::instance()->reset();
  // updateCleanupSettingsPopup();
  /*- CleanupParameterの更新 -*/  // CleanupSettingsModel::onSceneSwitched()
  CleanupParameters *cp = scene->getProperties()->getCleanupParameters();
  CleanupParameters::GlobalParameters.assign(cp);
  CacheFxCommand::instance()->onSceneLoaded();

#ifdef USE_SQLITE_HDPOOL
  TCacheResourcePool::instance()->setPath(
      QString::fromStdWString(
          ToonzFolder::getCacheRootFolder().getWideString()),
      QString::fromStdWString(project->getName().getWideName()),
      QString::fromStdWString(scene->getSceneName()));
#endif

  UnitParameters::setFieldGuideAspectRatio(
      scene->getProperties()->getFieldGuideAspectRatio());
  IconGenerator::instance()->invalidateSceneIcon();
  DvDirModel::instance()->refreshFolder(scenePath.getParentDir());
  // set dirty for xdts files since converted tnz is not yet saved
  TApp::instance()->getCurrentScene()->setDirtyFlag(isXdts);
  History::instance()->addItem(scenePath);
  if (updateRecentFile)
    RecentFiles::instance()->addFilePath(
        toQString(scenePath), RecentFiles::Scene,
        QString::fromStdString(scene->getProject()->getName().getName()));
  QApplication::restoreOverrideCursor();

  int forbiddenLevelCount = 0;
  for (int i = 0; i < scene->getLevelSet()->getLevelCount(); i++) {
    TXshLevel *xl = scene->getLevelSet()->getLevel(i);
    if (xl && xl->getSimpleLevel() &&
        xl->getSimpleLevel()->getProperties()->isForbidden())
      forbiddenLevelCount++;
  }
  if (forbiddenLevelCount > 0) {
    QString msg;
    msg = UiTranslations::text(QObject::tr(
              "There were problems loading the scene %1.\nSome levels have not "
              "been loaded because their version is not supported"))
              .arg(QString::fromStdWString(scenePath.getWideString()));
    if (!transitionQuiet()) DVGui::warning(msg);
    transitionStopped("load_problems");
  }

  bool exist = TSystem::doesExistFileOrLevel(
      scene->decodeFilePath(scene->getScenePath()));
  QAction *act = CommandManager::instance()->getAction(MI_RevertScene);
  if (act) act->setEnabled(exist);

  // check if the output dpi is incompatible with pixels only mode
  if (Preferences::instance()->getPixelsOnly() && !transitionQuiet()) {
    TPointD dpi = scene->getCurrentCamera()->getDpi();
    if (!areAlmostEqual(dpi.x, Stage::standardDpi, 0.1) ||
        !areAlmostEqual(dpi.y, Stage::standardDpi, 0.1)) {
      QString question = QObject::tr(
          "This scene is incompatible with pixels only mode of the current "
          "OpenToonz version.\nWhat would you like to do?");
      QString turnOffPixelAnswer = QObject::tr("Turn off pixels only mode");
      QString resizeSceneAnswer =
          QObject::tr("Keep pixels only mode on and resize the scene");
      int ret =
          DVGui::MsgBox(question, turnOffPixelAnswer, resizeSceneAnswer, 0);
      if (ret == 0) {
      }  // do nothing
      else if (ret == 1) {  // Turn off pixels only mode
        Preferences::instance()->setValue(pixelsOnly, false);
        app->getCurrentScene()->notifyPixelUnitSelected(false);
      } else {  // ret = 2 : Resize the scene
        TDimensionD camSize = scene->getCurrentCamera()->getSize();
        TDimension camRes(camSize.lx * Stage::standardDpi,
                          camSize.ly * Stage::standardDpi);
        scene->getCurrentCamera()->setRes(camRes);
        app->getCurrentScene()->setDirtyFlag(true);
        app->getCurrentXsheet()->notifyXsheetChanged();
      }
    }
  }

  // Check if the scene saved with the previous version AND the premultiply
  // option is set to PNG level setting
  if (scene->getVersionNumber() <
      VersionNumber(71, 1)) {  // V1.4 = 71.0 , V1.5 = 71.1
    QStringList modifiedPNGLevelNames;
    std::vector<TXshLevel *> levels;
    scene->getLevelSet()->listLevels(levels);
    for (auto level : levels) {
      if (!level || !level->getSimpleLevel()) continue;
      TFilePath path = level->getPath();
      if (path.isEmpty() || path.getType() != "png") continue;
      if (level->getSimpleLevel()->getProperties()->doPremultiply()) {
        level->getSimpleLevel()->getProperties()->setDoPremultiply(false);
        modifiedPNGLevelNames.append(QString::fromStdWString(level->getName()));
      }
    }
    if (!modifiedPNGLevelNames.isEmpty()) {
      if (!transitionQuiet())
        DVGui::info(
            UiTranslations::text(
                QObject::tr("The Premultiply options in the following levels "
                            "are disabled, since PNG files are premultiplied "
                            "on loading in the current version: %1"))
                .arg(modifiedPNGLevelNames.join(", ")));
      app->getCurrentScene()->setDirtyFlag(true);
    }
  }

  // Check if any column has visibility toggles with different states and the
  // "unify visibility toggles" option is enabled
  if (Preferences::instance()->isUnifyColumnVisibilityTogglesEnabled())
    ColumnCmd::unifyColumnVisibilityToggles();

  // caching raster levels
  int cacheRasterBehavior =
      Preferences::instance()->getRasterLevelCachingBehavior();
  if (cacheRasterBehavior != 0)  // not "On Demand"
    LevelCmd::loadAllUsedRasterLevelsAndPutInCache(cacheRasterBehavior ==
                                                   2);  // "All Icons & Images"

  printf("%s:%s loadScene() completed :\n", __FILE__, __FUNCTION__);

  // Load current Level's palette
  app->getPaletteController()->editLevelPalette();
  return true;
}

//===========================================================================
// IoCmd::loadScene()
//---------------------------------------------------------------------------

bool IoCmd::loadScene() {
  if (isSceneTransitionInProgress()) return false;
  TSelection *oldSelection =
      TApp::instance()->getCurrentSelection()->getSelection();
  FileSelection *fileSelection =
      dynamic_cast<FileSelection *>(TSelection::getCurrent());
  if (fileSelection) {
    std::vector<TFilePath> files;
    fileSelection->getSelectedFiles(files);
    if (files.size() == 1 && files[0] != TFilePath() &&
        files[0].getType() == "tnz")
      return loadScene(files[0]);
  }

  static LoadScenePopup *popup = 0;
  if (!popup) {
    popup = new LoadScenePopup();
  }
  int ret = popup->exec();
  if (ret == QDialog::Accepted) {
    return true;
  } else {
    TApp::instance()->getCurrentSelection()->setSelection(oldSelection);
    return false;
  }
}
//===========================================================================
// IoCmd::loadSubScene()
//---------------------------------------------------------------------------

bool IoCmd::loadSubScene() {
  TSelection *oldSelection =
      TApp::instance()->getCurrentSelection()->getSelection();
  FileSelection *fileSelection =
      dynamic_cast<FileSelection *>(TSelection::getCurrent());

  if (fileSelection) {
    IoCmd::LoadResourceArguments args;
    {
      std::vector<TFilePath> filePaths;
      fileSelection->getSelectedFiles(filePaths);

      args.resourceDatas.assign(filePaths.begin(), filePaths.end());
    }

    if (args.resourceDatas.size() == 1 &&
        args.resourceDatas[0].m_path != TFilePath() &&
        args.resourceDatas[0].m_path.getType() == "tnz") {
      loadResources(args);
      return true;
    }
  } else {
    static LoadSubScenePopup *popup = 0;
    if (!popup) {
      popup = new LoadSubScenePopup();
      popup->addFilterType("tnz");
    }
    int ret = popup->exec();
    if (ret == QDialog::Accepted) {
      TApp::instance()->getCurrentScene()->setDirtyFlag(false);
      return true;
    } else {
      TApp::instance()->getCurrentSelection()->setSelection(oldSelection);
      return false;
    }
  }
  return false;
}

bool IoCmd::loadSubScene(const TFilePath &scenePath) {
  IoCmd::LoadResourceArguments args(scenePath);

  if (args.resourceDatas.size() == 1 &&
      args.resourceDatas[0].m_path != TFilePath() &&
      args.resourceDatas[0].m_path.getType() == "tnz") {
    loadResources(args);
    return true;
  }

  return false;
}

std::vector<int>
    loadedPsdLevelIndex;  // memorizza gli indici dei livelli già caricati
                          // serve per identificare i subfolder caricati
                          // Trovare un metodo alternativo.

//! Returns the number of actually loaded levels
static int createSubXSheetFromPSDFolder(IoCmd::LoadResourceArguments &args,
                                        TXsheet *xsh, int &col0,
                                        int psdLevelIndex,
                                        PsdSettingsPopup *popup) {
  assert(popup->isFolder(psdLevelIndex));

  int row0  = 0;
  int &row1 = args.row1, &col1 = args.col1;

  TApp *app         = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();

  TXshLevel *cl = scene->createNewLevel(CHILD_XSHLEVEL);
  assert(cl);

  TXshChildLevel *childLevel = cl->getChildLevel();
  assert(childLevel);

  TXsheet *childXsh = childLevel->getXsheet();

  int count = 0, subCol0 = 0;
  for (int i = 0; i < popup->getFramesCount(psdLevelIndex); ++i) {
    if (popup->isSubFolder(psdLevelIndex, i)) {
      // se è un subfolder allora è un livello
      int levelIndex = popup->getSubfolderLevelIndex(psdLevelIndex, i);
      count += createSubXSheetFromPSDFolder(args, childXsh, subCol0, levelIndex,
                                            popup);
    } else {
      TFilePath psdpath = popup->getPsdFramePath(psdLevelIndex, i);
      TXshLevel *xl     = 0;
      try {
        xl = ::loadResource(scene, psdpath, args.castFolder, row0, col0, row1,
                            col1, false);
      } catch (TException &e) {
        error(QString::fromStdWString(e.getMessage()));
      }
      if (xl) {
        // lo importo nell'xsheet
        childXsh->exposeLevel(0, subCol0, xl);
        args.loadedLevels.push_back(xl);

        ++subCol0, ++count;
        loadedPsdLevelIndex.push_back(psdLevelIndex);
      }
    }
  }
  if (childXsh) {
    int rowCount = childXsh->getFrameCount();
    int r;
    for (r = 0; r < rowCount; r++)
      xsh->setCell(r, col0, TXshCell(cl, TFrameId(r + 1)));
    col0++;
  }
  return count;
}

//  Load a psd file
//! Returns the number of actually loaded levels
static int loadPSDResource(IoCmd::LoadResourceArguments &args,
                           bool updateRecentFile, PsdSettingsPopup *popup) {
  int &row0 = args.row0;
  int &col0 = args.col0;
  int &row1 = args.row1;
  int &col1 = args.col1;

  int count         = 0;
  TApp *app         = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();
  TXsheet *xsh      = scene->getXsheet();
  if (row0 == -1) row0 = app->getCurrentFrame()->getFrameIndex();
  if (col0 == -1) col0 = app->getCurrentColumn()->getColumnIndex();

  TXshLevel *cl     = 0;
  TXsheet *childXsh = 0;
  // if the option "expose in sub-xsheet" is ON"
  if (popup->subxsheet()) {
    cl = scene->createNewLevel(CHILD_XSHLEVEL);
    assert(cl);
    TXshChildLevel *childLevel = cl->getChildLevel();
    assert(childLevel);
    childXsh = childLevel->getXsheet();
  }
  int subCol0 = 0;
  loadedPsdLevelIndex.clear();
  // for each layer in psd
  for (int i = 0; i < popup->getPsdLevelCount(); i++) {
    if (popup->isFolder(i) && popup->getFolderOption() == 1) {
      if (find(loadedPsdLevelIndex.begin(), loadedPsdLevelIndex.end(), i) !=
          loadedPsdLevelIndex.end())
        continue;
      if (childXsh)
        count +=
            createSubXSheetFromPSDFolder(args, childXsh, subCol0, i, popup);
      else
        count += createSubXSheetFromPSDFolder(args, xsh, col0, i, popup);
    } else {
      TFilePath psdpath = popup->getPsdPath(i);
      TXshLevel *xl     = 0;

      try {
        xl = ::loadResource(scene, psdpath, args.castFolder, row0, col0, row1,
                            col1, !popup->subxsheet());
      } catch (TException &e) {
        error(QString::fromStdWString(e.getMessage()));
      }
      if (xl) {
        // lo importo nell'xsheet
        if (popup->subxsheet() && childXsh) {
          childXsh->exposeLevel(0, subCol0, xl);
          subCol0++;
        } else {
          // move the current column to the right
          col0++;
          app->getCurrentColumn()->setColumnIndex(col0);
        }
        args.loadedLevels.push_back(xl);
        count++;
      }
    }
  }
  if (childXsh) {
    int rowCount = childXsh->getFrameCount();
    int r;
    for (r = 0; r < rowCount; r++)
      xsh->setCell(row0 + r, col0, TXshCell(cl, TFrameId(r + 1)));
  }

  return count;
}

//===========================================================================
// IoCmd::loadResources(actualPaths[], castFolder, row, col)
//---------------------------------------------------------------------------

typedef IoCmd::LoadResourceArguments::ScopedBlock LoadScopedBlock;

struct LoadScopedBlock::Data {
  std::unique_ptr<DVGui::ProgressDialog>
      m_progressDialog;  //!< Progress dialog displayed on multiple paths.
  int m_loadedCount;     //!< Number of loaded levels.
  bool m_hasSoundLevel;  //!< Whether a sound level was loaded.

public:
  Data() : m_loadedCount(), m_hasSoundLevel() {}
};

//-----------------------------------------------------------------------------

LoadScopedBlock::ScopedBlock() : m_data(new Data) {}

//-----------------------------------------------------------------------------

LoadScopedBlock::~ScopedBlock() {
  if (m_data->m_loadedCount > 0) {
    TApp *app = TApp::instance();

    app->getCurrentXsheet()->notifyXsheetChanged();
    if (m_data->m_hasSoundLevel)
      app->getCurrentXsheet()->notifyXsheetSoundChanged();
    app->getCurrentScene()->notifyCastChange();
    app->getCurrentScene()->setDirtyFlag(true);
    app->getCurrentTool()->onImageChanged(
        (TImage::Type)app->getCurrentImageType());
  }
}

//-----------------------------------------------------------------------------

DVGui::ProgressDialog &LoadScopedBlock::progressDialog() const {
  if (!m_data->m_progressDialog.get()) {
    m_data->m_progressDialog.reset(
        new DVGui::ProgressDialog("", QObject::tr("Cancel"), 0, 0));
  }

  return *m_data->m_progressDialog;
}

//=============================================================================

int IoCmd::loadResources(LoadResourceArguments &args, bool updateRecentFile,
                         LoadScopedBlock *sb) {
  struct locals {
    static bool isDir(const LoadResourceArguments::ResourceData &rd) {
      return QFileInfo(rd.m_path.getQString()).isDir();
    }
  };  // locals

  if (args.resourceDatas.empty()) return 0;

  // Redirect to resource folders loading in case they're all dirs
  if (std::all_of(args.resourceDatas.begin(), args.resourceDatas.end(),
                  locals::isDir))
    return loadResourceFolders(args, sb);

  boost::optional<LoadScopedBlock> sb_;
  if (!sb) sb = (sb_ = boost::in_place()).get_ptr();

  int &row0 = args.row0, &col0 = args.col0, &row1 = args.row1,
      &col1 = args.col1;

  // Setup local variables
  TApp *app         = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();
  TXsheet *xsh      = scene->getXsheet();
  // use current frame/column if row/col is not set
  if (row0 == -1) row0 = app->getCurrentFrame()->getFrameIndex();
  if (col0 == -1) col0 = app->getCurrentColumn()->getColumnIndex();

  int rCount = args.resourceDatas.size(), loadedCount = 0;
  bool isSoundLevel = false;

  // show wait cursor in case of caching all images because it is time consuming
  if (args.cachingBehavior == LoadResourceArguments::ALL_ICONS_AND_IMAGES)
    QApplication::setOverrideCursor(Qt::WaitCursor);

  // Initialize progress dialog
  DVGui::ProgressDialog *progressDialog =
      (rCount > 1) ? &sb->progressDialog() : 0;

  if (progressDialog) {
    progressDialog->setModal(true);
    progressDialog->setMinimum(0);
    progressDialog->setMaximum(rCount);
    progressDialog->show();
  }

  // Initialize import dialog
  ResourceImportDialog importDialog;
  if (args.importPolicy != LoadResourceArguments::ASK_USER) {
    importDialog.setImportEnabled(args.importPolicy ==
                                  LoadResourceArguments::IMPORT);
  }

  int all = 0;  // Turn on to allow all duplicate
  std::vector<LoadResourceArguments::ResourceData>
      rds;  // Resources to be loaded

  // Loop for all the resources to import (Include subScene)
  for (int r = 0; r < rCount; ++r) {
    if (importDialog.aborted()) break;

    LoadResourceArguments::ResourceData rd(args.resourceDatas[r]);
    TFilePath path   = rd.m_path;
    QString origName = path.withoutParentDir().getQString();

    if (path.getType() == "pdf") {
      TFilePath convertedPath;
      if (!convertPdfToPngLevel(path, convertedPath)) continue;
      path = convertedPath;
    }

    if (!TFileType::isModelLevel(TFileType::getInfo(path)) &&
        !path.isLevelName())
      path = TFilePath(path.getLevelNameW()).withParentDir(path.getParentDir());

    // duplicate check
    auto isDuplicate =
        [&path,
         scene](const IoCmd::LoadResourceArguments::ResourceData &existingRd) {
          if (!existingRd.m_path.isAbsolute() || !path.isAbsolute())
            return scene->decodeFilePath(existingRd.m_path) ==
                   scene->decodeFilePath(path);
          else
            return existingRd.m_path == path;
        };
    if (std::find_if(rds.begin(), rds.end(), isDuplicate) != rds.end()) {
      if (!all) {
        QString question =
            UiTranslations::text(QObject::tr(
                "File '%1' will reload level '%2' as a duplicate column in the "
                "xsheet.\n\nAllow duplicate?"))
                .arg(origName)
                .arg(QString::fromStdString(path.getName()));
        QString Yes    = QObject::tr("Allow");
        QString YesAll = QObject::tr("Allow All Dups");
        QString No     = QObject::tr("No");
        QString NoAll  = QObject::tr("No to All Dups");
        int ret        = DVGui::MsgBox(question, Yes, YesAll, No, NoAll, 0);
        switch (ret) {
        case 2:
          all = 1;  // YesAll
        case 1:
          break;  // Yes
        case 4:
          all = 2;  // NoAll
        case 3:
          continue;
        }
      } else if (all == 2)
        continue;
    }

    if (progressDialog) {
      if (progressDialog->wasCanceled())
        break;
      else {
        progressDialog->setLabelText(
            UiTranslations::text(DVGui::ProgressDialog::tr("Importing \"%1\"..."))
                .arg(path.getQString()));
        progressDialog->setValue(r);

        QCoreApplication::processEvents();
      }
    }

    bool isLastResource = (r == rCount - 1);
    importDialog.setIsLastResource(isLastResource);

    bool isScene = (TFileType::getInfo(path) == TFileType::TOONZSCENE);

    if (scene->isExternPath(path) || isScene) {
      // extern resource: import or link?
      int ret = importDialog.askImportQuestion(path);
      if (ret == ResourceImportDialog::A_CANCEL) break;
    }

    // SCENE FILE
    if (isScene) {
      TFilePath oldDstFolder = importDialog.getDstFolder();
      TFilePath dstFolder = (Preferences::instance()->isSubsceneFolderEnabled())
                                ? TFilePath(path.getName())
                                : TFilePath();

      importDialog.setDstFolder(dstFolder);
      importDialog.setIsLastResource(false);

      // load the scene as subXsheet
      try {
        // what the load adds is recorded, to undo it as one step
        TFilePath castFolderParent;
        std::wstring castFolderName;
        if (dstFolder != TFilePath()) {
          castFolderParent = scene->getLevelSet()->getDefaultFolder() +
                             dstFolder.getParentDir();
          castFolderName = dstFolder.getWideName();
        }
        SubSceneLoadRecorder recorder(scene, castFolderParent, castFolderName);
        TXshLevel *xl = nullptr;
        try {
          xl = loadChildLevel(scene, path, row0, col0, importDialog);
        } catch (...) {
          // Explicit rollback may allocate while reconstructing the actual
          // added resources. Keep it out of a noexcept destructor/unwind.
          recorder.addUndo(nullptr, true);
          throw;
        }
        if (xl) {
          recorder.addUndo(xl);
          if (dstFolder != TFilePath())
            app->getCurrentScene()->notifyCastFolderAdded(
                scene->getLevelSet()->getDefaultFolder() + dstFolder);
          ++loadedCount;
          ++col0;
          args.loadedLevels.push_back(xl);
          app->getCurrentXsheet()->notifyXsheetSoundChanged();
        } else recorder.addUndo(nullptr, true);
      } catch (const TException &failure) {
        error(QObject::tr("Unable to load the sub-xsheet: %1").arg(QString::fromStdWString(failure.getMessage())));
      } catch (...) {
        error(QObject::tr("Unable to finish loading the sub-xsheet. Review the Scene Cast before continuing."));
      }

      importDialog.setIsLastResource(isLastResource);
      importDialog.setDstFolder(oldDstFolder);

      app->getCurrentColumn()->setColumnIndex(col0);

      continue;
    }
    // LEVEL FILE
    else {
      try {
        path = importDialog.process(scene, 0, path);
      } catch (std::string msg) {
        error(QString::fromStdString(msg));
        continue;
      }
      if (importDialog.aborted()) break;
    }

    rd.m_path = path;
    rds.push_back(rd);
  }

  if (args.renamePolicy != LoadResourceArguments::RenamePolicy::NEVER)
    renameResources(rds);
  if (args.convertPolicy != LoadResourceArguments::ConvertPolicy::NEVER)
    convertNAARaster2TLV(rds);

  if (progressDialog) progressDialog->setMaximum(rds.size());
  // LOAD IMPORTED FILE
  for (int i = 0; i < rds.size(); ++i) {
    TXshLevel *xl  = 0;
    TFilePath path = rds[i].m_path;

    if (progressDialog) {
      if (progressDialog->wasCanceled())
        break;
      else {
        progressDialog->setLabelText(
            UiTranslations::text(DVGui::ProgressDialog::tr("Loading \"%1\"..."))
                .arg(path.getQString()));
        progressDialog->setValue(i);

        QCoreApplication::processEvents();
      }
    }
    // LOAD PSD FILE
    if (path.getType() == "psd") {
      static PsdSettingsPopup *popup = 0;
      if (!popup) {
        popup = new PsdSettingsPopup();
      }
      popup->setPath(path);

      int ret = popup->exec();
      if (ret == 0) continue;

      loadedCount += loadPSDResource(args, updateRecentFile, popup);

      if (updateRecentFile)
        RecentFiles::instance()->addFilePath(
            toQString(scene->decodeFilePath(path)), RecentFiles::Level);
      continue;
    }

    // OpenEXR can carry several independently displayable images.  Keep the
    // normal path for the primary image, but offer the document-style load
    // when more than one displayable binding is available.  Numbered EXR
    // files remain the time axis; every binding becomes a sibling level.
    if (path.getType() == "exr" && args.doesFileActuallyExist && row1 == -1 &&
        col1 == -1) {
      std::string inspectionError;
      const TFilePath actualPath = scene->decodeFilePath(path);
      TFrameId loadingRangeFrom, loadingRangeTo;
      getLoadingLevelRange(loadingRangeFrom, loadingRangeTo);
      const bool hasLoadingRange   = loadingRangeFrom <= loadingRangeTo;
      const auto resetLoadingRange = []() {
        setLoadingLevelRange(TFrameId(1), TFrameId(0));
      };
      const std::vector<ExrLevel::Binding> bindings =
          ExrLevel::inspectBindings(actualPath, &inspectionError);

      if (bindings.empty() && !inspectionError.empty()) {
        resetLoadingRange();
        error(QString::fromUtf8(inspectionError.c_str()));
        continue;
      }

      if (bindings.size() > 1) {
        const QString question =
            UiTranslations::text(QObject::tr(
                "OpenEXR file '%1' contains %2 displayable images.\n"
                "How would you like to load it?"))
                .arg(path.withoutParentDir().getQString())
                .arg(static_cast<int>(bindings.size()));
        QList<QString> choices;
        choices.append(
            args.expose
                ? QObject::tr("All images as separate levels and columns")
                : QObject::tr("All images as separate levels"));
        choices.append(QObject::tr("Primary image only"));
        choices.append(QObject::tr("Choose parts and layers..."));

        const int choice =
            DVGui::RadioButtonMsgBox(DVGui::QUESTION, question, choices,
                                     TApp::instance()->getMainWindow());
        if (choice == 0) {
          resetLoadingRange();
          continue;
        }

        if (choice == 1 || choice == 3) {
          auto selected = bindings;
          if (choice == 3) {
            QDialog dialog(TApp::instance()->getMainWindow());
            dialog.setWindowTitle(QObject::tr("Import EXR layers"));
            auto *layout = new QVBoxLayout(&dialog);
            auto *list   = new QListWidget(&dialog);
            layout->addWidget(list);
            for (const auto &binding : bindings) {
              QString label = QString::fromStdWString(binding.label);
              if (binding.raw) label += QObject::tr(" (raw data)");
              auto *item = new QListWidgetItem(label, list);
              item->setCheckState(binding.primary ? Qt::Checked
                                                  : Qt::Unchecked);
            }
            auto *buttons = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
            layout->addWidget(buttons);
            QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                             &QDialog::accept);
            QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                             &QDialog::reject);
            dialog.resize(440, 360);
            selected.clear();
            if (dialog.exec() == QDialog::Accepted) {
              for (int n = 0; n < list->count(); ++n)
                if (list->item(n)->checkState() == Qt::Checked)
                  selected.push_back(bindings[n]);
            }
            if (selected.empty()) {
              resetLoadingRange();
              continue;
            }
          }
          int exrLoadedCount = 0;
          for (const ExrLevel::Binding &binding : selected) {
            // Every sibling receives the same one-shot subsequence filter;
            // TXshExrLevel::load() consumes and resets it after each load.
            if (hasLoadingRange)
              setLoadingLevelRange(loadingRangeFrom, loadingRangeTo);
            TXshLevel *bindingLevel = loadExrBinding(
                scene, rds[i], binding, args.castFolder, row0, col0,
                args.expose, rds[i].m_frameIdSet, args.xFrom, args.xTo,
                args.levelName, args.step, args.inc, args.frameCount,
                args.doesFileActuallyExist);
            if (!bindingLevel) continue;

            args.loadedLevels.push_back(bindingLevel);
            ++loadedCount;
            ++exrLoadedCount;

            // Retained EXR builders are intentionally lazy. Their source
            // document can back several sibling levels, so the generic
            // per-level eager image/icon pass would duplicate work.
            if (args.cachingBehavior != LoadResourceArguments::ON_DEMAND &&
                !dynamic_cast<TXshExrLevel *>(bindingLevel)) {
              TXshSimpleLevel *simpleLevel = bindingLevel->getSimpleLevel();
              if (simpleLevel) {
                const bool cacheImagesAsWell =
                    args.cachingBehavior ==
                    LoadResourceArguments::ALL_ICONS_AND_IMAGES;
                simpleLevel->loadAllIconsAndPutInCache(cacheImagesAsWell);
              }
            }
          }

          if (exrLoadedCount && updateRecentFile)
            RecentFiles::instance()->addFilePath(toQString(actualPath),
                                                 RecentFiles::Level);
          resetLoadingRange();
          continue;
        }
      }
    }

    // LOAD OTHER FILE
    try {
      // reuse TFrameIds retrieved by FileBrowser, m_frameIdSet
      xl =
          ::loadResource(scene, rds[i], args.castFolder, row0, col0, row1, col1,
                         args.expose, rds[i].m_frameIdSet, args.xFrom, args.xTo,
                         args.levelName, args.step, args.inc, args.frameCount,
                         args.doesFileActuallyExist, args.modelPosition);
      if (updateRecentFile &&
          (xl || (path.getType() != "mdl" && path.getType() != "svg"))) {
        RecentFiles::instance()->addFilePath(
            toQString(scene->decodeFilePath(
                xl && xl->getAMLevel() ? xl->getPath() : path)),
            RecentFiles::Level);
      }
    } catch (TException &e) {
      error(QString::fromStdWString(e.getMessage()));
    }

    // Reused levels, retained SVGs and cancelled imports can bypass the
    // standard loader. Do not pass their range to the next level.
    if (path.getType() == "exr" || path.getType() == "svg")
      setLoadingLevelRange(TFrameId(1), TFrameId(0));

    // if load success
    if (!xl) continue;
    isSoundLevel = isSoundLevel || xl->getType() == SND_XSHLEVEL;
    // register the loaded level to args
    args.loadedLevels.push_back(xl);
    // increment the number of loaded resources
    ++loadedCount;

    // load the image data of all frames to cache at the beginning
    if (args.cachingBehavior != LoadResourceArguments::ON_DEMAND &&
        !dynamic_cast<TXshExrLevel *>(xl)) {
      TXshSimpleLevel *simpleLevel = xl->getSimpleLevel();
      if (simpleLevel && (simpleLevel->getType() == TZP_XSHLEVEL ||
                          simpleLevel->getType() == OVL_XSHLEVEL)) {
        bool cacheImagesAsWell = (args.cachingBehavior ==
                                  LoadResourceArguments::ALL_ICONS_AND_IMAGES);
        simpleLevel->loadAllIconsAndPutInCache(cacheImagesAsWell);
      }
    }
  }

  if (loadedCount) app->getCurrentFrame()->setFrameIndex(row0);

  sb->data().m_loadedCount += loadedCount;
  sb->data().m_hasSoundLevel = sb->data().m_hasSoundLevel || isSoundLevel;

  // revert the cursor
  if (args.cachingBehavior == LoadResourceArguments::ALL_ICONS_AND_IMAGES)
    QApplication::restoreOverrideCursor();

  return loadedCount;
}

//===========================================================================
// IoCmd::exposeLevel(simpleLevel, row, col)
//---------------------------------------------------------------------------

bool IoCmd::exposeLevel(TXshSimpleLevel *sl, int row, int col, bool insert,
                        bool overWrite) {
  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
  assert(xsh);
  std::vector<TFrameId> fids;
  sl->getFids(fids);
  return exposeLevel(sl, row, col, fids, insert, overWrite);
}

//===========================================================================
// IoCmd::exposeLevel(simpleLevel, row, col)
//---------------------------------------------------------------------------

bool IoCmd::exposeLevel(TXshSimpleLevel *sl, int row, int col,
                        const std::vector<TFrameId> &fids, bool insert,
                        bool overWrite) {
  assert(sl);

  TApp *app    = TApp::instance();
  TXsheet *xsh = app->getCurrentXsheet()->getXsheet();
  assert(xsh);
  int frameCount              = fids.size();
  bool insertEmptyColumn      = false;
  const int columnCountBefore = xsh->getColumnCount();
  if (!insert && !overWrite)
    insertEmptyColumn = beforeCellsInsert(
        xsh, row, col, fids.size(), TXshColumn::toColumnType(sl->getType()));
  ExposeType type = eNone;
  if (insert) type = eShiftCells;
  if (overWrite) type = eOverWrite;
  ExposeLevelUndo *undo =
      new ExposeLevelUndo(sl, row, col, frameCount, insertEmptyColumn, type);
  undo->setColumnCountBefore(columnCountBefore);
  xsh->exposeLevel(row, col, sl, fids, overWrite);
  undo->setFids(fids);
  TUndoManager::manager()->add(undo);
  app->getCurrentXsheet()->notifyXsheetChanged();
  return true;
}

//===========================================================================
// exposeComment
//---------------------------------------------------------------------------

bool IoCmd::exposeComment(int row, int &col, QList<QString> commentList,
                          QString fileName) {
  TApp *app                         = TApp::instance();
  TXsheet *xsh                      = app->getCurrentXsheet()->getXsheet();
  TXshSoundTextColumn *textSoundCol = new TXshSoundTextColumn();
  textSoundCol->setXsheet(xsh);
  textSoundCol->createSoundTextLevel(row, commentList);
  bool columnInserted = beforeCellsInsert(xsh, row, col, commentList.size(),
                                          TXshColumn::eSoundTextType);
  xsh->insertColumn(col, textSoundCol);

  // Setto il nome di dafult della colonna al nome del file magpie.
  TStageObject *obj = xsh->getStageObject(TStageObjectId::ColumnId(col));
  std::string str   = fileName.toStdString();
  obj->setName(str);

  TUndoManager::manager()->add(
      new ExposeCommentUndo(textSoundCol, col, columnInserted, fileName));

  return true;
}

//===========================================================================
// importLipSync
//---------------------------------------------------------------------------

bool IoCmd::importLipSync(TFilePath levelPath, QList<TFrameId> frameList,
                          QList<QString> commentList, QString fileName) {
  TApp *app = TApp::instance();
  int col   = app->getCurrentColumn()->getColumnIndex();
  int row   = app->getCurrentFrame()->getFrameIndex();

  IoCmd::LoadResourceArguments args;
  IoCmd::LoadResourceArguments::ScopedBlock sb;

  // Create text column
  IoCmd::exposeComment(row, col, commentList, fileName);

  // Load Level
  args.resourceDatas.push_back(levelPath);
  args.expose = false;

  if (!IoCmd::loadResources(args, false, &sb)) {
    DVGui::error(UiTranslations::text(QObject::tr("It is not possible to load the level %1"))
                     .arg(toQString(levelPath)));
    return false;
  }

  // Expose Level in xsheet
  assert(args.loadedLevels.size() == 1);
  TXshLevel *loadedLevel = args.loadedLevels.at(0);

  std::vector<TFrameId> fids;
  for (int i = 0; i < frameList.size(); i++) fids.push_back(frameList.at(i));

  if (!IoCmd::exposeLevel(loadedLevel->getSimpleLevel(), row, col, fids)) {
    DVGui::error(UiTranslations::text(QObject::tr("It is not possible to load the level %1"))
                     .arg(toQString(levelPath)));
    return false;
  }
  return true;
}

// Use double value DPI as policy
// 0:Image DPI , -1:CameraDPI , other:value of dpi
void IoCmd::convertNAARaster2TLV(
    std::vector<LoadResourceArguments::ResourceData> &rds, bool askUser,
    double dpi, bool appendPalette) {
  struct locals {
    static bool checkConvertPolicy(const TFilePath &path) {
      switch (Preferences::instance()->getIntValue(convertPolicy)) {
      case 0:
        break;  // Ask every time
      case 1:
        return true;  // Always convert
      case 2:
        return false;  // Never convert
      }

      QString label = UiTranslations::text(QObject::tr(
                          "%1\n\nis an image sequence that can be converted "
                          "into a TLV format "
                          "\nWould you like to convert it?"))
                          .arg(path.getQString());

      QString checkBoxLabel = QObject::tr("Always do this action.");
      QStringList buttons;
      buttons << QObject::tr("Yes") << QObject::tr("No, use as is");

      DVGui::MessageAndCheckboxDialog *convertDialog =
          DVGui::createMsgandCheckbox(DVGui::QUESTION, label, checkBoxLabel,
                                      buttons, 1, Qt::Unchecked);

      int ret     = convertDialog->exec();
      int checked = convertDialog->getChecked();

      if (checked) {
        Preferences::instance()->setValue(convertPolicy, ret);
        TApp::instance()->getCurrentScene()->notifyImportPolicyChanged(ret);
      }

      return ret == 1;
    }

    static QImage loadFirstFrame(const TFilePath &first) {
      QImage image(first.getQString());
      // OpenToonz also supports compressed TGA files that Qt may not read.
      if (image.isNull() &&
          QString::fromStdString(first.getType()).toLower() == "tga") {
        try {
          TRasterP raster;
          if (TImageReader::load(first, raster) && raster)
            return rasterToQImage(raster, false);
        } catch (const TException &) {
          return QImage();
        }
      }
      return image;
    }

    static bool getRange(const TFilePath &path, int &from, int &to,
                         TFilePath &first) {
      TLevelP levelTmp;
      TLevelReaderP lrTmp = TLevelReaderP(path);
      if (lrTmp) {
        levelTmp = lrTmp->loadInfo();
        if (!levelTmp) return false;
        TLevel::Table *t = levelTmp->getTable();
        if (!t->empty()) {
          TFrameId start = t->begin()->first;
          TFrameId end   = t->rbegin()->first;
          if (start.getNumber() >= 0 && end.getNumber() >= 0) {
            TImageReaderP reader = lrTmp->getFrameReader(start);
            if (!reader) return false;
            from  = start.getNumber();
            to    = end.getNumber();
            first = reader->getFilePath();
            return true;
          }
        }
      }
      return false;
    }
  };  // Locals

  static const QStringList rasterExts = {"png", "jpg", "jpeg", "bmp", "tga"};
  TApp *app                           = TApp::instance();
  ToonzScene *scene                   = app->getCurrentScene()->getScene();
  for (auto &rd : rds) {
    TFilePath path = rd.m_path;
    if (path.getDots() == ".." &&
        rasterExts.contains(QString::fromStdString(path.getType()).toLower())) {
      if (!path.isAbsolute()) path = scene->decodeFilePath(path);
      TFilePath dstPath =
          path.getParentDir() + TFilePath(path.getName()).withType("tlv");
      int from, to;
      TFilePath first;
      if (!locals::getRange(path, from, to, first)) continue;
      bool painted;
      {
        const ImageUtils::NaaImage image(locals::loadFirstFrame(first));
        // Leave the raster sequence alone if its first frame can't be read.
        if (!image.isValid() || image.isAAImage()) continue;
        if (askUser && !locals::checkConvertPolicy(path)) continue;
        painted = image.isPaintedImage();
      }
      if (TSystem::doesExistFileOrLevel(dstPath)) {
        OverwriteDialog dialog;
        dstPath = dstPath.withName(dialog.execute(scene, dstPath, false));

        switch (dialog.getChoice()) {
        case OverwriteDialog::RENAME:
        case OverwriteDialog::KEEP_OLD:
          continue;
        case OverwriteDialog::OVERWRITE:
          TSystem::removeFileOrLevel(dstPath);
          TSystem::removeFileOrLevel(dstPath.withType("tpl"));
          break;
        default:
          continue;
        }
      }
      IoCmd::ConvertingPopup convertingPopup(TApp::instance()->getMainWindow(),
                                             path);
      if (painted) {
        convertingPopup.setMaximum(to - from + 1);
        convertingPopup.show();
        ImageUtils::convertNaa2Tlv(path, dstPath, from, to,
                                   convertingPopup.getNotifier(), 0, true, dpi);
        convertingPopup.hide();
        if (!convertingPopup.wasCanceled())
          rd = LoadResourceArguments::ResourceData(dstPath);
        return;
      }

      Convert2Tlv converter(path, TFilePath(), dstPath.getParentDir(),
                            QString::fromStdWString(dstPath.getWideName()),
                            from, to, false, TFilePath(), 0, 0, 50, true, true,
                            dpi);

      std::string e;
      converter.init(e);
      if (!e.empty()) {
        DVGui::warning(QString("%1\nFailed to Convert\n%2")
                           .arg(QString::fromStdString(e))
                           .arg(path.getQString()));
        continue;
      }
      int count = converter.getFramesToConvertCount();
      if (count) {
        convertingPopup.setMaximum(count);
        convertingPopup.show();
        for (int i = 0; i < count; ++i) {
          converter.convertNext(e);
          convertingPopup.setValue(i);
          if (convertingPopup.wasCanceled()) {
            converter.abort();
            break;
          }
        }
        convertingPopup.hide();
        if (!convertingPopup.wasCanceled())
          rd = LoadResourceArguments::ResourceData(dstPath);
      }
    }
  }
}

void IoCmd::renameResources(
    std::vector<LoadResourceArguments::ResourceData> &rds, bool askUser) {
  struct locals {
    // call when loading levels
    static bool matchSequencePattern(const TFilePath &path) {
      QRegularExpression pattern(
          R"(
  ^                           # Match the start of the string
  .*?                         # Optional prefix
  \d+                         # allow aFilePrefix<number>.ext
  \.                          # Match a dot (.)
  (png|jpg|jpeg|bmp|tga|tiff) # Image extensions
  $                           # Match the end of the string
)",
          QRegularExpression::CaseInsensitiveOption |
              QRegularExpression::ExtendedPatternSyntaxOption);
      return pattern.match(QString::fromStdString(path.getLevelName()))
          .hasMatch();
    };

    static bool checkRenamePolicy(const TFilePath &path) {
      switch (Preferences::instance()->getIntValue(renamePolicy)) {
      case 0:
        break;
      case 1:
        return true;
      case 2:
        return false;
      }
      QString label = UiTranslations::text(QObject::tr(
                          "Image sequence detected, but the filenames are "
                          "missing a separator: \n"
                          "OpenToonz requires a separator (such as an "
                          "underscore (_) or dot (.) \n"
                          "between the name and the frame number to recognize "
                          "sequences properly.\n"
                          "Example: A0001.png → A.0001.png\n"
                          "\nWould you like OpenToonz to automatically add a "
                          "dot to fix the sequence format?\n"
                          "\n%1 (and similar files)"))
                          .arg(path.getQString());

      QString checkBoxLabel = QObject::tr("Always do this action.");

      QStringList buttons;
      buttons << QObject::tr("Yes, add dot")
              << QObject::tr("No, treat as single frame");

      DVGui::MessageAndCheckboxDialog *renameDialog =
          DVGui::createMsgandCheckbox(DVGui::QUESTION, label, checkBoxLabel,
                                      buttons, 1, Qt::Unchecked);
      int ret     = renameDialog->exec();
      int checked = renameDialog->getChecked();
      if (checked) {
        Preferences::instance()->setValue(renamePolicy, ret);
        TApp::instance()->getCurrentScene()->notifyImportPolicyChanged(ret);
      }
      return ret == 1;
    };

    static bool isSharingSameParam(const TFilePath &path1,
                                   const TFilePath &path2) {
      std::wstring str1 = path1.getWideName();  // base name
      std::wstring str2 = path2.getWideName();

      str1.erase(std::remove_if(str1.begin(), str1.end(), ::iswdigit),
                 str1.end());
      str2.erase(std::remove_if(str2.begin(), str2.end(), ::iswdigit),
                 str2.end());

      return str1 == str2;
    }

    static TFilePath getLevelPath(TFilePath path) {
      std::wstring levelBaseName = path.getWideName();

      int i = levelBaseName.size();
      while (i > 0 && std::iswdigit(levelBaseName[i - 1])) {
        --i;
      }
      levelBaseName = levelBaseName.substr(0, i);

      if (!levelBaseName.size())
        levelBaseName = path.getParentDir().getWideName();
      return path.withName(levelBaseName).withFrame();
    }
  };  // locals

  TApp *app         = TApp::instance();
  ToonzScene *scene = app->getCurrentScene()->getScene();
  for (auto rd = rds.begin(); rd != rds.end(); ++rd) {
    TFilePath &path = rd->m_path;
    if (!locals::matchSequencePattern(path)) continue;
    if (askUser && !locals::checkRenamePolicy(path)) continue;
    TFilePath levelPath = scene->decodeFilePath(locals::getLevelPath(path));
    bool keepOld        = false;
    if (TSystem::doesExistFileOrLevel(levelPath)) {
      OverwriteDialog dialog;
      levelPath = levelPath.withName(dialog.execute(scene, levelPath, false));
      if (dialog.getChoice() == OverwriteDialog::OVERWRITE)
        TSystem::removeFileOrLevel(levelPath);
      else if (dialog.getChoice() == OverwriteDialog::KEEP_OLD)
        keepOld = true;
    }
    TFilePath &currentPath = rd->m_path;
    TFilePathSet files;
    files.push_back(scene->decodeFilePath(currentPath));
    auto nextRd = rd;
    nextRd++;
    for (; nextRd != rds.end();) {
      if ((currentPath.getParentDir() == nextRd->m_path.getParentDir()) &&
          (locals::isSharingSameParam(currentPath, nextRd->m_path))) {
        if (!keepOld) files.push_back(scene->decodeFilePath(nextRd->m_path));
        nextRd = rds.erase(nextRd);
      } else
        break;
    }
    if (keepOld) {
      currentPath = levelPath;
      continue;
    }
    if (files.empty()) continue;
    if (TSystem::renameImageSequence(
            files, levelPath,
            currentPath.getWideName()
                .substr(0, currentPath.getWideName().find_last_not_of(
                               L"0123456789") +
                               1)
                .size())) {
      QCoreApplication::processEvents();
      currentPath = levelPath;
    } else {
      // Failed to rename Files
      DVGui::warning(
          QString("Failed to rename files!\n%1").arg(rd->m_path.getQString()));
      break;
    }
  }
}

//===========================================================================
// If the scene will be saved in the different folder, check out the scene
// cast.
// if the cast contains the level specified with $scenefolder alias,
// open a warning popup notifying that such level will lose link.
// return false if cancelled.
bool IoCmd::takeCareSceneFolderItemsOnSaveSceneAs(
    ToonzScene *scene, const TFilePath &newPath, TXsheet *subxsh,
    QHash<TXshLevel *, TFilePath> &orgLevelPaths) {
  auto setPathToLevel = [&](TXshLevel *level, TFilePath fp) {
    // in case of saving subxsheet, the current scene will not be switched to
    // the saved one
    // so the level paths are needed to be reverted after saving
    if (subxsh) orgLevelPaths.insert(level, level->getPath());
    if (TXshSimpleLevel *sil = level->getSimpleLevel())
      sil->setPath(fp, true);
    else if (TXshPaletteLevel *pal = level->getPaletteLevel())
      pal->setPath(fp);
    else if (TXshSoundLevel *sol = level->getSoundLevel())
      sol->setPath(fp);
  };

  TFilePath oldSceneFolder =
      scene->decodeFilePath(scene->getScenePath()).getParentDir();
  TFilePath newSceneFolder = scene->decodeFilePath(newPath).getParentDir();

  // in case of saving in the same folder
  if (oldSceneFolder == newSceneFolder) return true;

  TLevelSet *levelSet = scene->getLevelSet();
  std::vector<TXshLevel *> levels;

  // in case of saving subxsheet, checking only used levels.
  if (subxsh) {
    std::set<TXshLevel *> saveSet;
    subxsh->getUsedLevels(saveSet);
    levels = std::vector<TXshLevel *>(saveSet.begin(), saveSet.end());
  }
  // in case of saving the scene (i.e. top xsheet)
  else
    levelSet->listLevels(levels);

  QList<TXshLevel *> sceneFolderLevels;
  QString str;
  int count = 0;
  for (TXshLevel *level : levels) {
    if (!level->getPath().isEmpty() &&
        TFilePath("$scenefolder").isAncestorOf(level->getPath())) {
      TFilePath levelFullPath = scene->decodeFilePath(level->getPath());
      // check if the path can be re-coded with the new scene folder path
      if (newSceneFolder.isAncestorOf(levelFullPath)) {
        // just replace the path without warning
        TFilePath fp =
            TFilePath("$scenefolder") + (levelFullPath - newSceneFolder);
        setPathToLevel(level, fp);
      }
      // if re-coding is not possible, then it needs to ask user's preference
      else {
        sceneFolderLevels.append(level);
        if (count < 10) {
          str.append("    " + QString::fromStdWString(level->getName()) + " (" +
                     level->getPath().getQString() + ")\n");
        }
        count++;
      }
    }
  }
  // list maximum 10 levels
  if (count > 10)
    str.append(UiTranslations::text(QObject::tr("    + %1 more level(s) \n")).arg(count - 10));

  // in case there is no items with $scenefolder
  if (sceneFolderLevels.isEmpty()) return true;

  str = QObject::tr(
            "The following level(s) use path with $scenefolder alias.\n\n") +
        str +
        QObject::tr(
            "\nThey will not be opened properly when you load the "
            "scene next time.\nWhat do you want to do?");

  int ret = DVGui::MsgBox(
      str, QObject::tr("Copy the levels to correspondent paths"),
      QObject::tr("Decode all $scenefolder aliases"),
      QObject::tr("Save the scene only"), QObject::tr("Cancel"), 0);
  if (ret == 4 || ret == 0) return false;

  if (ret == 1) {  // copy the levels case
    enum OVERWRITEPOLICY { ASK, YES_FOR_ALL, NO_FOR_ALL } policy = ASK;
    for (int i = 0; i < sceneFolderLevels.size(); i++) {
      TXshLevel *level = sceneFolderLevels.at(i);
      TFilePath fp     = level->getPath() - TFilePath("$scenefolder");
      fp               = fp.withParentDir(newSceneFolder);
      // check the level existence
      if (TSystem::doesExistFileOrLevel(fp)) {
        bool overwrite = (policy == YES_FOR_ALL);
        if (policy == ASK) {
          QString question =
              UiTranslations::text(QObject::tr(
                  "File %1 already exists.\nDo you want to overwrite it?"))
                  .arg(fp.getQString());
          int ret_overwrite = DVGui::MsgBox(
              question, QObject::tr("Overwrite"),
              QObject::tr("Overwrite for All"), QObject::tr("Don't Overwrite"),
              QObject::tr("Don't Overwrite for All"), 0);
          if (ret_overwrite == 0) return false;
          if (ret_overwrite == 1)
            overwrite = true;
          else if (ret_overwrite == 2) {
            overwrite = true;
            policy    = YES_FOR_ALL;
          } else if (ret_overwrite == 4)
            policy = NO_FOR_ALL;
        }
        if (!overwrite) continue;
      }

      TFilePath srcFp = scene->decodeFilePath(level->getPath());
      if (!TSystem::copyFileOrLevel(fp, srcFp))
        warning(UiTranslations::text(QObject::tr("Failed to overwrite %1")).arg(fp.getQString()));
      // copy the palette as well
      if (level->getType() == TZP_XSHLEVEL) {
        if (!TSystem::copyFileOrLevel(fp.withType("tpl"),
                                      srcFp.withType("tpl")))
          warning(UiTranslations::text(QObject::tr("Failed to overwrite %1"))
                      .arg(fp.withType("tpl").getQString()));
      }
    }
  } else if (ret == 2) {  // decode $scenefolder aliases case
    Preferences::PathAliasPriority oldPriority =
        Preferences::instance()->getPathAliasPriority();
    Preferences::instance()->setValue(pathAliasPriority,
                                      Preferences::ProjectFolderOnly);
    for (int i = 0; i < sceneFolderLevels.size(); i++) {
      TXshLevel *level = sceneFolderLevels.at(i);

      // decode and code again
      TFilePath fp =
          scene->codeFilePath(scene->decodeFilePath(level->getPath()));
      setPathToLevel(level, fp);
    }
    Preferences::instance()->setValue(pathAliasPriority, oldPriority);
  }

  // Save the scene only case (ret == 3), do nothing

  return true;
}

//===========================================================================
// Commands
//---------------------------------------------------------------------------

class SaveSceneCommandHandler final : public MenuItemHandler {
public:
  SaveSceneCommandHandler() : MenuItemHandler(MI_SaveScene) {}
  void execute() override { IoCmd::saveScene(); }
} saveSceneCommandHandler;

//---------------------------------------------------------------------------

class SaveLevelCommandHandler final : public MenuItemHandler {
public:
  SaveLevelCommandHandler() : MenuItemHandler(MI_SaveLevel) {}
  void execute() override {
    TXshSimpleLevel *sl = TApp::instance()->getCurrentLevel()->getSimpleLevel();
    if (!sl) {
      DVGui::warning(QObject::tr("No Current Level"));
      return;
    }
    ToonzScene *scene = TApp::instance()->getCurrentScene()->getScene();
    if (!scene) {
      DVGui::warning(QObject::tr("No Current Scene"));
      return;  // non dovrebbe succedere mai
    }
    // TFilePath levelPath = sl->getPath();
    // levelPath           = scene->decodeFilePath(levelPath);
    // if (!levelPath.isAbsolute() && (scene->isUntitled() ||
    // scene->getSceneName().empty())) {
    //   error(QObject::tr("Save the scene first") + levelPath.getQString());
    //   return;
    // }

    // reset the undo before save level
    if (Preferences::instance()->getBoolValue(resetUndoOnSavingLevel))
      TUndoManager::manager()->reset();

    if (!IoCmd::saveLevel()) error(QObject::tr("Save level Failed"));
  }
} saveLevelCommandHandler;

//-----------------------------------------------------------------------------

class SaveProjectTemplate final : public MenuItemHandler {
public:
  SaveProjectTemplate() : MenuItemHandler(MI_SaveDefaultSettings) {}
  void execute() override {
    QString question;
    question =
        QObject::tr("Are you sure you want to save the Default Settings?");
    int ret =
        DVGui::MsgBox(question, QObject::tr("Save"), QObject::tr("Cancel"), 0);
    if (ret == 2 || ret == 0) return;
    ToonzScene *scene = TApp::instance()->getCurrentScene()->getScene();
    try {
      TProjectManager::instance()->saveTemplate(scene);
    } catch (TSystemException se) {
      DVGui::warning(QString::fromStdWString(se.getMessage()));
      return;
    }
  }
} saveProjectTemplate;

//-----------------------------------------------------------------------------

namespace {
QByteArray readAMResource(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw std::runtime_error("Cannot read A:M resource: " + path.toStdString());
  const auto budget = qint64(otam::Limits().bytes);
  if (file.size() <= 0 || file.size() > budget)
    throw std::runtime_error(
        "A:M resource is empty or exceeds the source size limit: " +
        path.toStdString());
  auto bytes = file.read(budget + 1);
  if (bytes.size() > budget || file.error() != QFileDevice::NoError)
    throw std::runtime_error("Could not read the complete A:M resource: " +
                             path.toStdString());
  return bytes;
}

class ImportAMProject final : public MenuItemHandler {
public:
  ImportAMProject() : MenuItemHandler(MI_ImportAMProject) {}
  void execute() override {
    auto *app   = TApp::instance();
    auto *scene = app->getCurrentScene()->getScene();
    if (app->getCurrentFrame()->isEditingLevel() ||
        app->getCurrentFrame()->isPlaying() ||
        app->getCurrentXsheet()->getXsheet() != scene->getXsheet()) {
      DVGui::warning(
          QObject::tr("Stop playback and switch to the top scene Xsheet."));
      return;
    }
    const auto path = QFileDialog::getOpenFileName(
        app->getMainWindow(), QObject::tr("Import Animation:Master Project"),
        QString(), QObject::tr("Animation:Master Projects (*.prj *.PRJ)"));
    if (path.isEmpty() || scene != app->getCurrentScene()->getScene()) return;
    try {
      const int row = app->getCurrentFrame()->getFrameIndex();
      auto project  = otam::parseProject(
           readAMResource(path).toStdString(),
           scene->getProperties()->getOutputProperties()->getFrameRate(), row);
      const auto base =
          scene->decodeFilePath(TFilePath("+extras") + TFilePath("AM-Projects"))
              .getQString();
      if (!QDir().mkpath(base))
        throw std::runtime_error("Cannot create A:M project folder");
      QTemporaryDir folder(QDir(base).filePath("Import-XXXXXX"));
      if (!folder.isValid())
        throw std::runtime_error("Cannot create A:M asset folder");
      // Use generated names only. Names and paths inside a PRJ are untrusted.
      auto save = [&](QString fileName, const std::string &data) {
        const auto filePath = QDir(folder.path()).filePath(fileName);
        QSaveFile file(filePath);
        if (!file.open(QIODevice::WriteOnly) ||
            file.write(data.data(), qint64(data.size())) !=
                qint64(data.size()) ||
            !file.commit())
          throw std::runtime_error("Cannot save embedded A:M asset");
        return TFilePath(filePath.toStdWString());
      };
      std::vector<TFilePath> paths;
      int animated = 0;
      for (const auto &model : project.models) {
        paths.push_back(
            save(QStringLiteral("Model_%1.mdl").arg(int(paths.size()) + 1),
                 model.source));
        if (!model.animation.tracks.empty()) ++animated;
      }
      int saved = 0;
      for (const auto &action : project.actions)
        save(QStringLiteral("Action_%1.act").arg(++saved), action);

      int col      = std::max(0, app->getCurrentColumn()->getColumnIndex());
      int selected = col, loaded = 0, bound = 0;
      {
        TUndoScopedBlock undo;
        for (size_t i = 0; i < paths.size(); ++i) {
          auto &model = project.models[i];
          ProjectPlacement placement;
          if (!model.animation.tracks.empty())
            placement.animation = std::make_shared<otam::BoneAnimation>(
                std::move(model.animation));
          placement.visible = !animated || bool(placement.animation);
          IoCmd::LoadResourceArguments::ResourceData rd(paths[i]);
          std::vector<TFrameId> fids{TFrameId(1)};
          int end = -1;
          if (!loadLevel(scene, rd, TFilePath(), row, col, -1, end, true, fids,
                         TFrameId(1), TFrameId(1),
                         QString::fromStdString(model.name).toStdWString(),
                         model.frames, 1, model.frames, true, std::nullopt,
                         nullptr, &placement))
            continue;
          folder.setAutoRemove(false);
          if (placement.visible) selected = col;
          if (placement.animation) ++bound;
          ++loaded;
          ++col;
        }
      }
      if (!loaded) throw std::runtime_error("No A:M model could be loaded");
      app->getCurrentXsheet()->notifyXsheetChanged();
      app->getCurrentScene()->notifyCastChange();
      app->getCurrentScene()->setDirtyFlag(true);
      app->getCurrentColumn()->setColumnIndex(selected);
      app->getCurrentTool()->onImageChanged(
          (TImage::Type)app->getCurrentImageType());
      auto message =
          QObject::tr(
              "Loaded %1 of %2 models. Applied %3 bone Actions. Saved %4 "
              "Action files in %5.\nChoreographies were skipped.")
              .arg(loaded)
              .arg(int(paths.size()))
              .arg(bound)
              .arg(saved)
              .arg(folder.path());
      if (animated)
        message += "\n" + QObject::tr(
                              "Static columns are hidden to avoid overlapping "
                              "the animation.");
      for (const auto &warning : project.warnings)
        message += "\n" + QString::fromStdString(warning);
      DVGui::info(message);
    } catch (const TException &e) {
      DVGui::error(QString::fromStdWString(e.getMessage()));
    } catch (const std::exception &e) {
      DVGui::error(QString::fromUtf8(e.what()));
    }
  }
} importAMProject;

class ImportAMChoreography final : public MenuItemHandler {
public:
  ImportAMChoreography() : MenuItemHandler(MI_ImportAMChoreography) {}
  void execute() override {
    auto *app = TApp::instance();
    if (app->getCurrentFrame()->isEditingLevel() ||
        app->getCurrentXsheet()->getXsheet() !=
            app->getCurrentScene()->getScene()->getXsheet()) {
      DVGui::warning(QObject::tr(
          "Switch to the top scene Xsheet to import a choreography."));
      return;
    }
    const auto path = QFileDialog::getOpenFileName(
        app->getMainWindow(), QObject::tr("Import A:M Choreography"), QString(),
        QObject::tr("Animation:Master Choreographies (*.cho *.CHO)"));
    if (path.isEmpty()) return;
    try {
      const auto bytes        = readAMResource(path);
      const auto choreography = otam::parseChoreography(
          std::string(bytes.constData(), std::size_t(bytes.size())));
      auto *scene          = app->getCurrentScene()->getScene();
      const QDir sourceDir = QFileInfo(path).absoluteDir();
      std::map<std::size_t, TFilePath> paths;
      // Resolve each unique source once. Instances keep only a source index;
      // geometry and the native preview mesh are shared by all its columns.
      for (const auto &instance : choreography.instances) {
        if (paths.count(instance.model)) continue;
        const auto &model = choreography.models.at(instance.model);
        QString modelPath;
        if (!model.source.empty()) {
          const auto source = QByteArray::fromStdString(model.source);
          const auto digest =
              QCryptographicHash::hash(source, QCryptographicHash::Sha256)
                  .toHex();
          const auto coded =
              TFilePath("+extras") + TFilePath("AM-Choreography") +
              TFilePath((QString::fromLatin1(digest) + ".mdl").toStdWString());
          modelPath = scene->decodeFilePath(coded).getQString();
          const QFileInfo info(modelPath);
          if (info.exists()) {
            if (readAMResource(modelPath) != source)
              throw std::runtime_error("An extracted model has changed: " +
                                       modelPath.toStdString());
          } else {
            if (!QDir().mkpath(info.absolutePath()))
              throw std::runtime_error(
                  "Could not create the extracted model folder");
            QSaveFile output(modelPath);
            if (!output.open(QIODevice::WriteOnly) ||
                output.write(source) != source.size() || !output.commit())
              throw std::runtime_error("Could not save an embedded model: " +
                                       modelPath.toStdString());
          }
        } else {
          auto reference = QString::fromStdString(model.path);
          reference.replace('\\', '/');
          modelPath = QDir::isAbsolutePath(reference)
                          ? reference
                          : sourceDir.filePath(reference);
          if (!QFileInfo(modelPath).isFile()) {
            // Moving an A:M package often invalidates an absolute Windows path.
            const auto beside =
                sourceDir.filePath(QFileInfo(reference).fileName());
            if (QFileInfo(beside).isFile())
              modelPath = beside;
            else {
              modelPath = QFileDialog::getOpenFileName(
                  app->getMainWindow(),
                  QObject::tr("Locate A:M Model: %1").arg(reference),
                  sourceDir.absolutePath(),
                  QObject::tr("Animation:Master Models (*.mdl *.MDL)"));
              if (modelPath.isEmpty()) return;
            }
          }
          if (QFileInfo(modelPath).suffix().compare("mdl",
                                                    Qt::CaseInsensitive) != 0)
            throw std::runtime_error(
                "A choreography model must reference an .mdl file");
        }
        paths.emplace(
            instance.model,
            TFilePath(QFileInfo(modelPath).canonicalFilePath().toStdWString()));
      }
      const int row = app->getCurrentFrame()->getFrameIndex();
      int column    = std::max(0, app->getCurrentColumn()->getColumnIndex());
      int loaded    = 0;
      std::set<TFilePath> failedSources;
      QProgressDialog progress(
          QObject::tr("Loading A:M models…"), QObject::tr("Cancel"), 0,
          int(choreography.instances.size()), app->getMainWindow());
      progress.setWindowModality(Qt::WindowModal);
      progress.setMinimumDuration(0);
      int processed = 0;
      {
        TUndoScopedBlock undo;
        for (const auto &instance : choreography.instances) {
          progress.setValue(processed++);
          QApplication::processEvents();
          if (progress.wasCanceled()) break;
          progress.setLabelText(
              QObject::tr("Loading %1")
                  .arg(QString::fromStdString(instance.name)));
          const auto &modelPath = paths.at(instance.model);
          if (failedSources.count(modelPath)) continue;
          IoCmd::LoadResourceArguments::ResourceData rd(modelPath);
          std::vector<TFrameId> fids{TFrameId(1)};
          int endColumn     = -1;
          const auto &model = choreography.models.at(instance.model);
          const auto levelName =
              model.source.empty()
                  ? std::wstring()
                  : QString::fromStdString(model.name).toStdWString();
          auto *level =
              loadLevel(scene, rd, TFilePath(), row, column, -1, endColumn,
                        true, fids, TFrameId(1), TFrameId(1), levelName, 1, 1,
                        1, true, std::nullopt, &instance);
          if (!level) {
            failedSources.insert(modelPath);
            continue;
          }
          ++loaded;
          ++column;
        }
      }
      progress.close();
      if (loaded) {
        app->getCurrentXsheet()->notifyXsheetChanged();
        app->getCurrentScene()->notifyCastChange();
        app->getCurrentScene()->setDirtyFlag(true);
        app->getCurrentColumn()->setColumnIndex(column - 1);
        app->getCurrentTool()->onImageChanged(
            (TImage::Type)app->getCurrentImageType());
      }
      QString message =
          QObject::tr(
              "Imported %1 of %2 model instances as columns.\n"
              "This imports the starting layout only. Cameras, lights, "
              "constraints and animation are not imported.")
              .arg(loaded)
              .arg(qulonglong(choreography.instances.size()));
      for (const auto &warning : choreography.warnings)
        message += "\n" + QString::fromStdString(warning);
      DVGui::info(message);
    } catch (const TException &e) {
      DVGui::error(QString::fromStdWString(e.getMessage()));
    } catch (const std::exception &e) {
      DVGui::error(QString::fromUtf8(e.what()));
    }
  }
} importAMChoreography;
}  // namespace

class OpenRecentSceneFileCommandHandler final : public MenuItemHandler {
public:
  OpenRecentSceneFileCommandHandler() : MenuItemHandler(MI_OpenRecentScene) {}
  void execute() override {
    QAction *act = CommandManager::instance()->getAction(MI_OpenRecentScene);
    DVMenuAction *menu = dynamic_cast<DVMenuAction *>(act->menu());
    int index          = menu->getTriggeredActionIndex();
    QString path =
        RecentFiles::instance()->getFilePath(index, RecentFiles::Scene);
    IoCmd::loadScene(TFilePath(path.toStdWString()), false);
    RecentFiles::instance()->moveFilePath(index, 0, RecentFiles::Scene);
  }
} openRecentSceneFileCommandHandler;

//-----------------------------------------------------------------------------

class OpenRecentLevelFileCommandHandler final : public MenuItemHandler {
public:
  OpenRecentLevelFileCommandHandler() : MenuItemHandler(MI_OpenRecentLevel) {}
  void execute() override {
    QAction *act = CommandManager::instance()->getAction(MI_OpenRecentLevel);
    DVMenuAction *menu = dynamic_cast<DVMenuAction *>(act->menu());
    int index          = menu->getTriggeredActionIndex();
    QString path =
        RecentFiles::instance()->getFilePath(index, RecentFiles::Level);
    IoCmd::LoadResourceArguments args(TFilePath(path.toStdWString()));
    args.cachingBehavior = (IoCmd::LoadResourceArguments::CacheRasterBehavior)
                               Preferences::instance()
                                   ->getRasterLevelCachingBehavior();
    if (TFilePath(path.toStdWString()).getType() == "mdl") {
      IoCmd::loadResources(args);
      return;
    }
    IoCmd::loadResources(args, false);

    RecentFiles::instance()->moveFilePath(index, 0, RecentFiles::Level);
    if (args.loadedLevels.empty()) {
      QString msg;
      msg = UiTranslations::text(QObject::tr("It is not possible to load the %1 level.")).arg(path);
      DVGui::error(msg);
    }
  }
} openRecentLevelFileCommandHandler;

//-----------------------------------------------------------------------------

class ClearRecentSceneFileListCommandHandler final : public MenuItemHandler {
public:
  ClearRecentSceneFileListCommandHandler()
      : MenuItemHandler(MI_ClearRecentScene) {}
  void execute() override {
    RecentFiles::instance()->clearRecentFilesList(RecentFiles::Scene);
  }
} clearRecentSceneFileListCommandHandler;

//-----------------------------------------------------------------------------

class ClearRecentLevelFileListCommandHandler final : public MenuItemHandler {
public:
  ClearRecentLevelFileListCommandHandler()
      : MenuItemHandler(MI_ClearRecentLevel) {}
  void execute() override {
    RecentFiles::instance()->clearRecentFilesList(RecentFiles::Level);
  }
} clearRecentLevelFileListCommandHandler;

//-----------------------------------------------------------------------------

class ReloadSceneCommandHandler final : public MenuItemHandler {
public:
  ReloadSceneCommandHandler() : MenuItemHandler(MI_ReloadScene) {}
  void execute() override {
    auto *handle = TApp::instance()->getCurrentScene();
    auto *scene  = handle->getScene();
    if (!scene) return;

    const auto scenePin = handle->retainScene();
    {
      IoCmd::SceneTransitionGuard transition;
      if (!transition.isAdmitted()) return;
      if (scene->isUntitled()) {
        int choice = DVGui::MsgBox(
            QObject::tr("This scene has never been saved. Save it before "
                        "reloading?"),
            QObject::tr("Save"), QObject::tr("Cancel"), 0);
        if (choice != 1 || handle->getScene() != scene || !IoCmd::saveScene())
          return;
      }
      if (handle->getScene() != scene ||
          !saveSceneIfNeededImpl(QObject::tr("Reload"), {}, transition, false))
        return;
    }
    if (handle->getScene() != scene) return;

    // Save As may have assigned a new path.
    scene = handle->getScene();
    if (!scene || scene->isUntitled()) return;
    const TFilePath path = scene->decodeFilePath(scene->getScenePath());
    if (path.isEmpty() || !TSystem::doesExistFileOrLevel(path)) {
      DVGui::warning(
          QObject::tr("The scene %1 doesn't exist.").arg(toQString(path)));
      return;
    }
    IoCmd::loadScene(path, false, false);
  }
} reloadSceneCommandHandler;

//-----------------------------------------------------------------------------

class RevertScene final : public MenuItemHandler {
public:
  RevertScene() : MenuItemHandler(MI_RevertScene) {}
  void execute() override {
    TSceneHandle *sceneHandle = TApp::instance()->getCurrentScene();
    ToonzScene *scene         = sceneHandle->getScene();
    assert(scene);
    TFilePath path       = scene->getScenePath();
    TFilePath decodePath = scene->decodeFilePath(scene->getScenePath());
    if (!TSystem::doesExistFileOrLevel(decodePath)) {
      DVGui::warning(UiTranslations::text(QObject::tr("The scene %1 doesn't exist."))
                         .arg(toQString(decodePath)));
      return;
    }
    if (sceneHandle->getDirtyFlag()) {
      int ret = DVGui::MsgBox(
          QString(
              QObject::tr("Revert: the current scene has been modified.\nAre "
                          "you sure you want to revert to previous version?")),
          QString(QObject::tr("Revert")), QString(QObject::tr("Cancel")));
      if (ret == 2 || ret == 0) return;
    }
    IoCmd::loadScene(path, false, false);
  }
} RevertScene;

//=============================================================================
// Overwrite palette
//-----------------------------------------------------------------------------
class OverwritePaletteCommandHandler final : public MenuItemHandler {
public:
  OverwritePaletteCommandHandler() : MenuItemHandler(MI_OverwritePalette) {}

  void execute() override {
    TXshLevel *level = TApp::instance()->getCurrentLevel()->getLevel();
    TPalette *rasterPalette = TApp::instance()
                                  ->getPaletteController()
                                  ->getCurrentLevelPalette()
                                  ->getPalette();
    const bool emptyRasterPalette =
        !level && rasterPalette &&
        FullColorPalette::instance()->isFullColorPalette(rasterPalette);
    if (!level && !emptyRasterPalette) {
      DVGui::warning("No current level.");
      return;
    }
    TXshSimpleLevel *sl  = level ? level->getSimpleLevel() : nullptr;
    TXshPaletteLevel *pl = level ? level->getPaletteLevel() : nullptr;
    if (!sl && !pl && !emptyRasterPalette) {
      DVGui::warning("Current level has no palette.");
      return;
    }
    /*-- SimpleLevel/PaletteLevelの場合毎にパレット/パスの取得の仕方を変える
     * --*/
    TPalette *palette;
    TFilePath palettePath;
    /*- SimpleLevelの場合 -*/
    if (emptyRasterPalette) {
      palette     = rasterPalette;
      palettePath = FullColorPalette::instance()->getPath();
    } else if (sl) {
      palette = sl->getPalette();
      if (!palette) {
        DVGui::warning("No current palette");
        return;
      }
      if (sl->getPath().getType() == "pli")
        palettePath = sl->getPath();
      else if (sl->getType() & FULLCOLOR_TYPE)
        palettePath = FullColorPalette::instance()->getPath();
      else
        palettePath = sl->getPath().withType("tpl");
    }
    /*- PaletteLevelの場合 -*/
    else if (pl) {
      palette = pl->getPalette();
      if (!palette) {
        DVGui::warning("No current palette");
        return;
      }
      palettePath = pl->getPath();
    } else {
      DVGui::warning("This level is not SimpleLevel or PaletteLevel");
      return;
    }

    QString question;
    int ret;
    if (sl && sl->getPath().getType() == "pli") {
      question = "Saving " + toQString(palettePath) +
                 "\nThis command will overwrite the level data as well.  Are "
                 "you sure ?";
      ret =
          DVGui::MsgBox(question, QObject::tr("OK"), QObject::tr("Cancel"), 0);
    } else {
      question = "Do you want to overwrite current palette to " +
                 toQString(palettePath) + " ?";
      ret = DVGui::MsgBox(question, QObject::tr("Overwrite"),
                          QObject::tr("Don't Overwrite"), 0);
    }
    if (ret == 2 || ret == 0) return;

    ToonzScene *scene = TApp::instance()->getCurrentScene()->getScene();
    if (!palettePath.isAbsolute() && scene) {
      palettePath = scene->decodeFilePath(palettePath);
    }

    try {
      if (sl && sl->getPath().getType() == "pli")
        sl->save(palettePath, TFilePath(), true);
      else if (emptyRasterPalette || (sl && sl->getType() & FULLCOLOR_TYPE))
        FullColorPalette::instance()->savePalette(scene);
      else
        StudioPalette::instance()->save(palettePath, palette);
    } catch (const TException &e) {
      DVGui::warning(UiTranslations::text(QObject::tr("Could not save the palette.\n%1"))
                         .arg(QString::fromStdWString(e.getMessage())));
      return;
    }
    /*- Dirtyフラグの変更 -*/
    if (sl)
      sl->getPalette()->setDirtyFlag(false);
    else if (pl)
      pl->getPalette()->setDirtyFlag(false);
    else if (emptyRasterPalette)
      palette->setDirtyFlag(false);

    if (Preferences::instance()->getBoolValue(resetUndoOnSavingLevel))
      TUndoManager::manager()->reset();

    TApp::instance()
        ->getPaletteController()
        ->getCurrentLevelPalette()
        ->notifyPaletteDirtyFlagChanged();
  }
} overwritePaletteCommandHandler;

//=============================================================================
// Save the shared raster palette as the global default
//-----------------------------------------------------------------------------
class SaveAsDefaultRasterPaletteCommandHandler final : public MenuItemHandler {
public:
  SaveAsDefaultRasterPaletteCommandHandler()
      : MenuItemHandler(MI_SaveAsDefaultRasterPalette) {}

  void execute() override {
    TApp *app = TApp::instance();
    TPaletteP palette(app->getCurrentPalette()->getPalette());
    FullColorPalette *fullColorPalette = FullColorPalette::instance();
    TXshLevel *level                   = app->getCurrentLevel()->getLevel();
    if (!palette || palette->isCleanupPalette() ||
        !fullColorPalette->isFullColorPalette(palette.getPointer()) ||
        palette.getPointer() != app->getPaletteController()
                                    ->getCurrentLevelPalette()
                                    ->getPalette() ||
        (level && level->getType() != OVL_XSHLEVEL)) {
      DVGui::warning(QObject::tr("Select a raster drawing palette first."));
      return;
    }

    const TFilePath path = fullColorPalette->getDefaultPalettePath();
    QString question     = QObject::tr(
            "Save the current raster drawing palette as the global default?\n\n"
                "Projects with their own raster palette will keep using it.");
    if (TSystem::doesExistFileOrLevel(path))
      question +=
          UiTranslations::text(QObject::tr("\n\nThis will overwrite %1.")).arg(path.getQString());
    if (DVGui::MsgBox(question, QObject::tr("Save"), QObject::tr("Cancel"),
                      0) != 1)
      return;

    try {
      fullColorPalette->saveAsDefault(palette.getPointer());
      StudioPalette::instance()->notifyTreeChange();
    } catch (const TException &e) {
      DVGui::warning(
          UiTranslations::text(QObject::tr("Could not save the default raster palette.\n%1"))
              .arg(QString::fromStdWString(e.getMessage())));
    } catch (...) {
      DVGui::warning(QObject::tr("Could not save the default raster palette."));
    }
  }
} saveAsDefaultRasterPaletteCommandHandler;

//=============================================================================
// Save scene and levels
//-----------------------------------------------------------------------------
class SaveAllCommandHandler final : public MenuItemHandler {
public:
  SaveAllCommandHandler() : MenuItemHandler(MI_SaveAll) {}
  void execute() override { IoCmd::saveAll(); }
} saveAllCommandHandler;

//=============================================================================
// Save all levels
//-----------------------------------------------------------------------------
class SaveAllLevelsCommandHandler : public MenuItemHandler {
public:
  SaveAllLevelsCommandHandler() : MenuItemHandler(MI_SaveAllLevels) {}
  void execute() { IoCmd::saveNonSceneFiles(); }
} saveAllLevelsCommandHandler;
