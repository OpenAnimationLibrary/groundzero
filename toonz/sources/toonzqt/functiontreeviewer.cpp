

// TnzCore includes
#include "toonzqt/uitranslations.h"
#include "tsystem.h"
#include "tstream.h"
#include "tfilepath_io.h"
#include "tfunctorinvoker.h"

// TnzBase includes
#include "tunit.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "tmacrofx.h"
#include "tparamchange.h"
#include "tdoublekeyframe.h"
#include "tfxmaterial.h"

// TnzExt includes
#include "ext/plasticskeleton.h"

// TnzLib includes
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/fxdag.h"
#include "toonz/txshzeraryfxcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsoundcolumn.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tfxhandle.h"
#include "toonz/tobjecthandle.h"

// TnzQt includes
#include "toonzqt/functionviewer.h"
#include "toonzqt/dvdialog.h"
#include "toonzqt/gutil.h"
#include "toonzqt/plasticvertexselection.h"
#include "tw/stringtable.h"

// Qt includes
#include <QMenu>
#include <QAction>
#include <QFileDialog>
#include <QMouseEvent>
#include <QMetaObject>
#include <QPointer>
#include <QColor>
#include <QPixmap>
#include <QApplication>  // for drag&drop
#include <QDrag>
#include <QMimeData>
#include <map>
#include <stdexcept>
#include <functional>

#include "toonzqt/functiontreeviewer.h"

//*************************************************************************************
//    ChannelGroup specialization  definition
//*************************************************************************************

namespace {

class ParamChannelGroup final : public FunctionTreeModel::ParamWrapper,
                                public FunctionTreeModel::ChannelGroup {
public:
  QString m_materialCaption;
  ParamChannelGroup(TParam *param, const std::wstring &fxId,
                    std::string &paramName);

  void refresh() override;
  void *getInternalPointer() const override;
  QString getShortName() const override {
    return m_materialCaption.isEmpty() ? ChannelGroup::getShortName() : m_materialCaption;
  }
  QString getLongName() const override { return getShortName(); }
};

//=============================================================================

class SkVDChannelGroup final : public FunctionTreeModel::ChannelGroup {
public:
  StageObjectChannelGroup *m_stageObjectGroup;  //!< Parent stage object group
  const QString *m_vxName;                      //!< The associated vertex name

public:
  SkVDChannelGroup(const QString *vxName, StageObjectChannelGroup *stageGroup)
      : ChannelGroup(*vxName)
      , m_stageObjectGroup(stageGroup)
      , m_vxName(vxName) {}

  QString getShortName() const override {
    return m_stageObjectGroup->getShortName();
  }
  QString getLongName() const override { return *m_vxName; }

  void *getInternalPointer() const override { return (void *)m_vxName; }

  static inline bool compareStr(const TreeModel::Item *item,
                                const QString &str) {
    const QString &thisStr =
        static_cast<const SkVDChannelGroup *>(item)->getLongName();
    return (QString::localeAwareCompare(thisStr, str) < 0);
  }

  QVariant data(int role) const override;
};

//=============================================================================

// The id an fx is listed with. The column fxs of the level columns that use
// the time remap have no fx id: they are listed by their column ("Col1").
std::wstring fxGroupId(const TFx *fx) {
  if (fx->getFxId().empty())
    if (const TColumnFx *columnFx = dynamic_cast<const TColumnFx *>(fx))
      return columnFx->getColumnId();
  return fx->getFxId();
}

}  // namespace

//=============================================================================
//
// ChannelGroup
//
//-----------------------------------------------------------------------------

FunctionTreeModel::ChannelGroup::ChannelGroup(const QString &name)
    : m_name(name), m_showFilter(ShowAllChannels) {}

//-----------------------------------------------------------------------------

FunctionTreeModel::ChannelGroup::~ChannelGroup() {}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::ChannelGroup::isActive() const {
  // Analyze children. If one is active, this is active too.
  int c, childCount = getChildCount();
  for (c = 0; c != childCount; ++c)
    if (static_cast<Item *>(getChild(c))->isActive()) return true;

  return false;
}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::ChannelGroup::isAnimated() const {
  // Same for the animated feature, this is animate if any of its children is.
  int c, childCount = getChildCount();
  for (c = 0; c != childCount; ++c)
    if (static_cast<Item *>(getChild(c))->isAnimated()) return true;

  return false;
}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::ChannelGroup::isIgnored() const {
  // Same for the ignored ones, show warning icon if any of its children is.
  int c, childCount = getChildCount();
  for (c = 0; c != childCount; ++c)
    if (static_cast<Item *>(getChild(c))->isIgnored()) return true;

  return false;
}

//-----------------------------------------------------------------------------

QVariant FunctionTreeModel::ChannelGroup::data(int role) const {
  if (role == Qt::DisplayRole)
    return m_sourceAvailable ? getLongName()
                             : tr("%1 (source unavailable)").arg(getLongName());
  else if (role == Qt::DecorationRole) {
    if (m_keyTrack) {
      const auto color = m_keyTrack->swatch();
      if (color.isValid()) {
        QPixmap pixmap(14, 14);
        pixmap.fill(color);
        return pixmap;
      }
    }
    bool animated = isAnimated();
    bool active   = isActive();
    bool ignored  = (animated) ? isIgnored() : false;

    if (active) {
      static QIcon folderAnimOpen(createQIcon("folder_anim_on"));
      static QIcon folderAnimClose(createQIcon("folder_anim"));
      static QIcon folderOpen(createQIcon("folder_on"));
      static QIcon folderClose(createQIcon("folder"));
      static QIcon ignoredOn(":Resources/paramignored_on.svg");

      return animated ? (isOpen() ? folderAnimOpen
                                  : (ignored ? ignoredOn : folderAnimClose))
                      : (isOpen() ? folderOpen : folderClose);
    } else {
      static QIcon folderAnimOpen(createQIcon("folder_anim_inactive_on"));
      static QIcon folderAnimClose(createQIcon("folder_anim_inactive"));
      static QIcon folderOpen(createQIcon("folder_inactive_on"));
      static QIcon folderClose(createQIcon("folder_inactive"));
      static QIcon ignoredOff(":Resources/paramignored_off.svg");

      return animated ? (isOpen() ? folderAnimOpen
                                  : (ignored ? ignoredOff : folderAnimClose))
                      : (isOpen() ? folderOpen : folderClose);
    }
  } else
    return Item::data(role);
}

//-----------------------------------------------------------------------------

//! \todo     This is \a not recursive - I guess it should be...?
void FunctionTreeModel::ChannelGroup::applyShowFilter() {
  int i, itemCount = getChildCount();
  for (i = 0; i < itemCount; i++) {
    FunctionTreeModel::Channel *channel =
        dynamic_cast<FunctionTreeModel::Channel *>(getChild(i));
    /*--- ChannelGroupの内部も同じフィルタで更新する ---*/
    if (!channel) {
      FunctionTreeModel::ChannelGroup *channelGroup =
          dynamic_cast<FunctionTreeModel::ChannelGroup *>(getChild(i));
      if (!channelGroup) continue;

      channelGroup->setShowFilter(m_showFilter);
      continue;
    }

    bool showItem = (m_showFilter == ShowAllChannels) ||
                    channel->getParam()->hasKeyframes();

    QModelIndex modelIndex = createIndex();
    getModel()->setRowHidden(i, modelIndex, !showItem);

    if (!showItem) channel->setIsActive(false);
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::ChannelGroup::setShowFilter(ShowFilter showFilter) {
  m_showFilter = showFilter;
  applyShowFilter();
}

//-----------------------------------------------------------------------------

QString FunctionTreeModel::ChannelGroup::getIdName() const {
  QString tmpName = QString(m_name);
  tmpName.remove(QChar(' '), Qt::CaseInsensitive);
  tmpName = tmpName.toLower();

  FunctionTreeModel::ChannelGroup *parentGroup =
      dynamic_cast<FunctionTreeModel::ChannelGroup *>(getParent());
  if (parentGroup) {
    return parentGroup->getIdName() + QString(".") + tmpName;
  }
  return tmpName;
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::ChannelGroup::setChildrenAllActive(bool active) {
  for (int i = 0; i < getChildCount(); i++) {
    // for Channel
    FunctionTreeModel::Channel *channel =
        dynamic_cast<FunctionTreeModel::Channel *>(getChild(i));
    if (channel) {
      channel->setIsActive(active);
      continue;
    }
    // for ChannelGroup
    else {
      FunctionTreeModel::ChannelGroup *channelGroup =
          dynamic_cast<FunctionTreeModel::ChannelGroup *>(getChild(i));
      if (channelGroup) {
        channelGroup->setChildrenAllActive(active);
        continue;
      }
    }
  }
}

//=============================================================================
//
// StageObjectChannelGroup
//
//-----------------------------------------------------------------------------

StageObjectChannelGroup::StageObjectChannelGroup(TStageObject *stageObject)
    : m_stageObject(stageObject)
    , m_plasticGroup()
    , m_amChannels(stageObject->is3DTransformEnabled()) {
  m_stageObject->addRef();
}

//-----------------------------------------------------------------------------

void *StageObjectChannelGroup::getInternalPointer() const {
  return m_amChannels ? static_cast<void *>(
                            m_stageObject->getParam(TStageObject::T_RotationX))
                      : static_cast<void *>(m_stageObject);
}

StageObjectChannelGroup::~StageObjectChannelGroup() {
  m_stageObject->release();
}

//-----------------------------------------------------------------------------

QVariant StageObjectChannelGroup::data(int role) const {
  if (role == Qt::DisplayRole) {
    std::string name = (m_stageObject->getId().isTable())
                           ? FunctionTreeView::tr("Table").toStdString()
                           : m_stageObject->getName();
    std::string id   = m_stageObject->getId().toString();

    return (name == id) ? QString::fromStdString(name)
                        : QString::fromStdString(id + " (" + name + ")");

  } else if (role == Qt::ForegroundRole) {
    FunctionTreeModel *model = dynamic_cast<FunctionTreeModel *>(getModel());
    if (!model) return QColor(Qt::black);
    FunctionTreeView *view = dynamic_cast<FunctionTreeView *>(model->getView());
    if (!view || !model->getCurrentStageObject()) return QColor(Qt::black);
    TStageObjectId currentId = model->getCurrentStageObject()->getId();
    return m_stageObject->getId() == currentId
               ? view->getViewer()->getCurrentTextColor()
               : view->getTextColor();
  } else
    return ChannelGroup::data(role);
}

//-----------------------------------------------------------------------------

QString StageObjectChannelGroup::getShortName() const {
  return QString::fromStdString(m_stageObject->getName());
}

//-----------------------------------------------------------------------------

QString StageObjectChannelGroup::getLongName() const {
  return QString::fromStdString(m_stageObject->getFullName());
}

//-----------------------------------------------------------------------------

QString StageObjectChannelGroup::getIdName() const {
  return QString::fromStdString(m_stageObject->getId().toString()).toLower();
}

//=============================================================================
//
// FxChannelGroup
//
//-----------------------------------------------------------------------------

FxChannelGroup::FxChannelGroup(TFx *fx, bool referenceOnly)
    : m_referenceOnly(referenceOnly), m_fx(fx) {
  if (m_fx) m_fx->addRef();
}

//-----------------------------------------------------------------------------

FxChannelGroup::~FxChannelGroup() {
  if (m_fx) m_fx->release();
  m_fx = 0;
}

//-----------------------------------------------------------------------------

QString FxChannelGroup::getShortName() const {
  return QString::fromStdWString(fxGroupId(m_fx));
}

//-----------------------------------------------------------------------------

QString FxChannelGroup::getLongName() const {
  return QString::fromStdWString(fxGroupId(m_fx));
}

//-----------------------------------------------------------------------------

QVariant FxChannelGroup::data(int role) const {
  if (role == Qt::DecorationRole) {
    bool isAnimated                 = false;
    TParamContainer *paramContainer = m_fx->getParams();
    int i;
    for (i = 0; i < paramContainer->getParamCount(); i++) {
      if (!paramContainer->getParam(i)->hasKeyframes()) continue;
      isAnimated = true;
      break;
    }
    bool isOneChildActive = false;
    for (i = 0; i < getChildCount(); i++) {
      FunctionTreeModel::Channel *channel =
          dynamic_cast<FunctionTreeModel::Channel *>(getChild(i));
      if (!channel || !channel->isActive()) continue;
      isOneChildActive = true;
      break;
    }
    bool ignored = (isAnimated) ? isIgnored() : false;
    if (isOneChildActive) {
      static QIcon folderAnimOpen(createQIcon("folder_anim_on"));
      static QIcon folderAnimClose(createQIcon("folder_anim"));
      static QIcon folderOpen(createQIcon("folder_on"));
      static QIcon folderClose(createQIcon("folder"));
      static QIcon ignoredOn(":Resources/paramignored_on.svg");

      return isAnimated ? (isOpen() ? folderAnimOpen
                                    : (ignored ? ignoredOn : folderAnimClose))
                        : (isOpen() ? folderOpen : folderClose);
    } else {
      static QIcon folderAnimOpen(createQIcon("folder_anim_inactive_on"));
      static QIcon folderAnimClose(createQIcon("folder_anim_inactive"));
      static QIcon folderOpen(createQIcon("folder_inactive_on"));
      static QIcon folderClose(createQIcon("folder_inactive"));
      static QIcon ignoredOff(":Resources/paramignored_off.svg");

      return isAnimated ? (isOpen() ? folderAnimOpen
                                    : (ignored ? ignoredOff : folderAnimClose))
                        : (isOpen() ? folderOpen : folderClose);
    }
  } else if (role == Qt::DisplayRole) {
    std::wstring name = m_fx->getName();
    std::wstring id   = fxGroupId(m_fx);
    // a column fx is listed by its column only
    if (name == id || dynamic_cast<const TColumnFx *>(m_fx))
      return QString::fromStdWString(id);
    else
      return QString::fromStdWString(id + L" (" + name + L")");
  } else if (role == Qt::ForegroundRole) {
    FunctionTreeModel *model = dynamic_cast<FunctionTreeModel *>(getModel());
    if (!model) return QColor(Qt::black);
    FunctionTreeView *view = dynamic_cast<FunctionTreeView *>(model->getView());
    if (!view) return QColor(Qt::black);
    TFx *currentFx = model->getCurrentFx();
    return m_fx == currentFx ? view->getViewer()->getCurrentTextColor()
                             : view->getTextColor();
  } else
    return Item::data(role);
}

//-----------------------------------------------------------------------------

QString FxChannelGroup::getIdName() const {
  return QString::fromStdWString(fxGroupId(m_fx)).toLower();
}

//-----------------------------------------------------------------------------

void FxChannelGroup::refresh() {
  TMacroFx *macroFx = dynamic_cast<TMacroFx *>(m_fx);

  int i, childrenCount = getChildCount();
  for (i = 0; i < childrenCount; ++i) {
    FunctionTreeModel::ParamWrapper *wrap =
        dynamic_cast<FunctionTreeModel::ParamWrapper *>(getChild(i));
    assert(wrap);

    TParam *param = 0;
    {
      TParamContainer *paramContainer = 0;
      if (macroFx) {
        const std::wstring &fxId = wrap->getFxId();
        TFx *subFx               = macroFx->getFxById(fxId);
        if (!subFx) continue;

        paramContainer = subFx->getParams();
      } else
        paramContainer = m_fx->getParams();

      param = paramContainer->getParam(wrap->getParam()->getName());
    }

    assert(param);
    wrap->setParam(param);

    ParamChannelGroup *paramGroup = dynamic_cast<ParamChannelGroup *>(wrap);
    if (paramGroup) paramGroup->refresh();
  }
}

//=============================================================================
//
// ParamChannelGroup
//
//-----------------------------------------------------------------------------

ParamChannelGroup::ParamChannelGroup(TParam *param, const std::wstring &fxId,
                                     std::string &paramName)
    : ParamWrapper(param, fxId)
    , ChannelGroup(
          param->hasUILabel()
              ? QString::fromStdString(param->getUILabel())
              : QString::fromStdWString(TStringTable::translate(paramName))) {}

//-----------------------------------------------------------------------------

void *ParamChannelGroup::getInternalPointer() const {
  return this->m_param.getPointer();
}

//-----------------------------------------------------------------------------

void ParamChannelGroup::refresh() {
  TParamSet *paramSet = dynamic_cast<TParamSet *>(m_param.getPointer());
  if (!paramSet) return;

  if (paramSet->getName() == "materialColors") {
    m_materialCaption = QObject::tr("Materials");
    auto *model = dynamic_cast<FunctionTreeModel *>(getModel());
    auto *fxGroup = dynamic_cast<FxChannelGroup *>(getParent());
    if (!model || !fxGroup) return;
    TFx *fx = fxGroup->getFx();
    if (auto *macro = dynamic_cast<TMacroFx *>(fx)) fx = macro->getFxById(getFxId());
    std::map<std::string, QString> names;
    if (auto *source = dynamic_cast<TFxMaterialSource *>(fx)) {
      try {
        const auto materials = source->getMaterials();
        for (std::size_t i = 0; i < materials.size(); ++i)
          names[materials[i].key] = QString("%1: %2").arg(int(i + 1))
              .arg(QString::fromStdString(materials[i].name));
      } catch (const std::exception &) {
        // A missing/replaced asset must not hide its saved animation curves.
      }
    }
    QList<TreeModel::Item *> children;
    for (int i = 0; i < paramSet->getParamCount(); ++i) {
      TPixelParamP color = paramSet->getParam(i);
      if (!color) continue;
      std::string key = paramSet->getParamName(i);
      children.push_back(new ParamChannelGroup(color.getPointer(), getFxId(), key));
    }
    // Reuse by parameter identity, never by a model-dependent row or name.
    // Reused groups retain expansion, active curves and selection.
    setChildren(children);
    for (auto *item : children) {
      auto *group = static_cast<ParamChannelGroup *>(item);
      TPixelParamP color = group->getParam();
      for (auto curve : {color->getRed(), color->getGreen(), color->getBlue()}) {
        auto *channel = new FunctionTreeModel::Channel(model, curve.getPointer(), "", getFxId());
        group->appendChild(channel);
        // Keep the FX owner for preview notifications and current-FX selection.
        channel->setChannelGroup(fxGroup);
      }
    }
    for (int i = 0; i < getChildCount(); ++i) {
      auto *group = static_cast<ParamChannelGroup *>(getChild(i));
      auto found = names.find(group->getParam()->getName());
      group->m_materialCaption = found != names.end() ? found->second :
          UiTranslations::text(QObject::tr("Inactive material %1")).arg(i + 1);
    }
    applyShowFilter();
    return;
  }

  int c, childrenCount = getChildCount();
  for (c = 0; c < childrenCount; ++c) {
    FunctionTreeModel::ParamWrapper *wrap =
        dynamic_cast<FunctionTreeModel::ParamWrapper *>(getChild(c));
    assert(wrap);

    TParamP currentParam = wrap->getParam();
    assert(currentParam);

    int p = paramSet->getParamIdx(wrap->getParam()->getName());
    assert(p < paramSet->getParamCount());

    TParamP param = paramSet->getParam(p);
    wrap->setParam(param);
  }
}

//=============================================================================
//
// SkVDChannelGroup
//
//-----------------------------------------------------------------------------

QVariant SkVDChannelGroup::data(int role) const {
  if (role == Qt::ForegroundRole) {
    // Check whether current selection is a PlasticVertex one - in case, paint
    // it selection color
    // if this group refers to current vertex
    FunctionTreeModel *model = dynamic_cast<FunctionTreeModel *>(getModel());
    if (!model) return QColor(Qt::black);
    FunctionTreeView *view = dynamic_cast<FunctionTreeView *>(model->getView());
    if (!view || !model->getCurrentStageObject()) return QColor(Qt::black);

    if (PlasticVertexSelection *vxSel =
            dynamic_cast<PlasticVertexSelection *>(TSelection::getCurrent()))
      if (TStageObject *obj = model->getCurrentStageObject())
        if (obj == m_stageObjectGroup->m_stageObject)
          if (const SkDP &sd = obj->getPlasticSkeletonDeformation()) {
            int vIdx = *vxSel;

            if (vIdx >= 0 &&
                sd->skeleton(vxSel->skeletonId())->vertex(vIdx).name() ==
                    getLongName())
              return view->getViewer()->getCurrentTextColor();
          }
    return view->getTextColor();
  } else
    return ChannelGroup::data(role);
}

//=============================================================================
//
// Channel
//
//-----------------------------------------------------------------------------

FunctionTreeModel::Channel::Channel(FunctionTreeModel *model,
                                    TDoubleParam *param,
                                    std::string paramNamePref,
                                    std::wstring fxId)
    : ParamWrapper(param, fxId)
    , m_model(model)
    , m_group(0)
    , m_isActive(false)
    , m_paramNamePref(paramNamePref) {}

//-----------------------------------------------------------------------------

FunctionTreeModel::Channel::~Channel() {
  m_model->onChannelDestroyed(this);
  if (m_isActive) getParam()->removeObserver(this);
}

//-----------------------------------------------------------------------------

void *FunctionTreeModel::Channel::getInternalPointer() const {
  return this->m_param.getPointer();
}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::Channel::isAnimated() const {
  return m_param->hasKeyframes();
}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::Channel::isIgnored() const {
  if (!isAnimated()) return false;
  TDoubleParam *dp = dynamic_cast<TDoubleParam *>(m_param.getPointer());
  if (!dp) return false;
  FunctionTreeView *view = dynamic_cast<FunctionTreeView *>(m_model->m_view);
  // Generic parameter editors and scene transitions need not have an Xsheet.
  TXsheetHandle *handle = view ? view->getXsheetHandle() : nullptr;
  TXsheet *xsheet = handle ? handle->getXsheet() : nullptr;
  return xsheet && xsheet->isReferenceManagementIgnored(dp);
}

//-----------------------------------------------------------------------------

QVariant FunctionTreeModel::Channel::data(int role) const {
  if (role == Qt::DecorationRole) {
    static QIcon paramAnimOn(":Resources/paramanim_on.svg");
    static QIcon paramAnimOff(":Resources/paramanim_off.svg");
    static QIcon paramOn(":Resources/param_on.svg");
    static QIcon paramOff(":Resources/param_off.svg");
    static QIcon paramIgnoredOn(":Resources/paramignored_on.svg");
    static QIcon paramIgnoredOff(":Resources/paramignored_off.svg");

    if (isIgnored()) return isActive() ? paramIgnoredOn : paramIgnoredOff;

    return m_param->hasKeyframes() ? isActive() ? paramAnimOn : paramAnimOff
           : isActive()            ? paramOn
                                   : paramOff;
  } else if (role == Qt::DisplayRole) {
    if (m_param->hasUILabel()) {
      return QString::fromStdString(m_param->getUILabel());
    }
    std::string name            = m_paramNamePref + m_param->getName();
    std::wstring translatedName = TStringTable::translate(name);
    if (m_fxId.size() > 0)
      return QString::fromStdWString(translatedName + L" (" + m_fxId + L")");
    return QString::fromStdWString(translatedName);
  } else if (role == Qt::ForegroundRole) {
    // 130221 iwasawa
    FunctionTreeView *view = dynamic_cast<FunctionTreeView *>(m_model->m_view);
    if (!view) return QColor(Qt::black);
    return (isCurrent()) ? view->getViewer()->getCurrentTextColor()
                         : view->getTextColor();
  } else if (role == Qt::ToolTipRole) {
    if (isIgnored())
      return tr(
          "Some key(s) in this parameter loses original reference in "
          "expression.\nManually changing any keyframe will clear the "
          "warning.");
    return TreeModel::Item::data(role);
  } else
    return TreeModel::Item::data(role);
}

//-----------------------------------------------------------------------------

QString FunctionTreeModel::Channel::getShortName() const {
  if (!m_referencePath.empty()) return QString::fromStdString(m_referencePath);
  if (m_param->hasUILabel()) {
    return QString::fromStdString(m_param->getUILabel());
  }
  std::string name            = m_paramNamePref + m_param->getName();
  std::wstring translatedName = TStringTable::translate(name);
  return QString::fromStdWString(translatedName);
}

//-----------------------------------------------------------------------------

QString FunctionTreeModel::Channel::getLongName() const {
  QString name = getShortName();
  auto *material = dynamic_cast<ParamChannelGroup *>(getParent());
  if (material && !material->m_materialCaption.isEmpty())
    name = material->getShortName() + " " + name;
  if (getChannelGroup()) name = getChannelGroup()->getLongName() + " " + name;
  return name;
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::Channel::setParam(const TParamP &param) {
  if (param.getPointer() == m_param.getPointer()) return;

  TParamP oldParam = m_param;
  m_param          = param;

  if (m_isActive) {
    oldParam->removeObserver(this);
    param->addObserver(this);
  }
}

//-----------------------------------------------------------------------------
/*! in order to show the expression name in the tooltip
 */
QString FunctionTreeModel::Channel::getExprRefName() const {
  // Reference maintenance paths also include hidden and dynamic sets that the
  // native token registry may not expose as user-enterable expression names.
  if (!m_referencePath.empty()) return QString();
  auto *material = dynamic_cast<ParamChannelGroup *>(getParent());
  // The expression token registry does not yet register dynamic material paths.
  // Do not advertise a reference made from a display name that cannot resolve.
  if (material && !material->m_materialCaption.isEmpty()) return QString();
  // The curves of the offset layers of a stage object are not referred to by
  // expressions, their tree parent is not the stage object group
  StageObjectChannelGroup *ownerGroup =
      dynamic_cast<StageObjectChannelGroup *>(m_group);
  if (ownerGroup && getParent() != ownerGroup) return QString();
  QString tmpName;
  if (m_param->hasUILabel())
    tmpName = QString::fromStdString(m_param->getUILabel());
  else
    tmpName = QString::fromStdWString(
        TStringTable::translate(m_paramNamePref + m_param->getName()));
  /*--- stage
   * objectパラメータの場合、TableにあわせてtmpNameを代表的なExpression名にする---*/
  StageObjectChannelGroup *stageGroup =
      dynamic_cast<StageObjectChannelGroup *>(m_group);
  if (stageGroup) {
    if (tmpName == "Y")
      tmpName = "y";
    else if (tmpName == "X")
      tmpName = "x";
    else if (tmpName == "Z")
      tmpName = "z";
    else if (tmpName == "Rotation")
      tmpName = "rot";
    else if (tmpName == "Scale H")
      tmpName = "sx";
    else if (tmpName == "Scale V")
      tmpName = "sy";
    else if (tmpName == "Shear H")
      tmpName = "shx";
    else if (tmpName == "Shear V")
      tmpName = "shy";
    else if (tmpName == "Rotation X")
      tmpName = "rotx";
    else if (tmpName == "Rotation Y")
      tmpName = "roty";
    else if (tmpName == "posPath")
      tmpName = "path";
    else if (tmpName == "Scale")
      tmpName = "sc";
    else
      tmpName = tmpName.toLower();

    return stageGroup->getIdName() + QString(".") + tmpName;
  }

  // expression for fx parameters
  // see txsheetexpr.cpp for generation of actual tokens

  tmpName.remove(QChar(' '), Qt::CaseInsensitive);
  tmpName.remove(QChar('/'));
  tmpName.remove(QChar('-'));
  tmpName = tmpName.toLower();

  FunctionTreeModel::ChannelGroup *parentGroup =
      dynamic_cast<FunctionTreeModel::ChannelGroup *>(getParent());
  if (parentGroup) {
    // the column fxs (time remap) are not registered in the expression grammar
    FxChannelGroup *fxGroup = dynamic_cast<FxChannelGroup *>(parentGroup);
    if (fxGroup && dynamic_cast<TColumnFx *>(fxGroup->getFx())) return "";
    return QString("fx.") + parentGroup->getIdName() + QString(".") + tmpName;
  } else
    return "";
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::Channel::setIsActive(bool active) {
  if (active == m_isActive) return;

  m_isActive = active;
  m_model->refreshActiveChannels();
  if (m_isActive) {
    getParam()->addObserver(this);
    /*--- これが最初にVisibleにしたChannelの場合 ---*/
    if (!m_model->m_currentChannel) {
      setIsCurrent(true);
      m_model->emitCurveSelected(getParam());
    }
  } else {
    getParam()->removeObserver(this);
    if (isCurrent()) {
      setIsCurrent(false);
      m_model->emitCurveSelected(0);
    }
  }

  m_model->emitDataChanged(this);
}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::Channel::isCurrent() const {
  return m_model->m_currentChannel == this;
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::Channel::setIsCurrent(bool current) {
  Channel *oldCurrent = m_model->m_currentChannel;
  if (current) {
    // this channel must become the current
    if (oldCurrent == this) return;  // already it is: nothing to do
    m_model->m_currentChannel = this;

    // change the current fx if the FxChannelGroup is clicked
    FxChannelGroup *fxGroup = dynamic_cast<FxChannelGroup *>(m_group);
    if (fxGroup && m_model->getFxHandle()) {
      m_model->getFxHandle()->setFx(fxGroup->getFx());
    }
    // or, change the current object if the stageObjectChannelGroup is clicked
    else {
      StageObjectChannelGroup *stageObjectGroup =
          dynamic_cast<StageObjectChannelGroup *>(m_group);
      if (stageObjectGroup && m_model->getObjectHandle()) {
        m_model->getObjectHandle()->setObjectId(
            stageObjectGroup->getStageObject()->getId());
      }
    }

    // the current channel must be active
    if (!m_isActive) {
      m_isActive = true;
      m_model->refreshActiveChannels();
      getParam()->addObserver(this);
    }
    // refresh the old current (if !=0) and the new one
    if (oldCurrent) m_model->emitDataChanged(oldCurrent);
    m_model->emitDataChanged(this);
    m_model->emitCurveSelected(getParam());
    // scroll the column to ensure visible the current channel
    m_model->emitCurrentChannelChanged(this);
  } else {
    // this channel is not the current anymore
    if (oldCurrent != this) return;  // it was not: nothing to do
    m_model->m_currentChannel = 0;
    // refresh the channel
    m_model->emitDataChanged(this);
  }
}

//-----------------------------------------------------------------------------

bool FunctionTreeModel::Channel::isHidden() const {
  return getChannelGroup()->getShowFilter() ==
             ChannelGroup::ShowAnimatedChannels &&
         !getParam()->hasKeyframes();
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::Channel::onChange(const TParamChange &ch) {
  if (m_editorCurve)
    emit m_model->editorCurveChanged();
  else
    m_model->onChange(ch);
}

//=============================================================================
//
// FunctionTreeModel
//
//-----------------------------------------------------------------------------

FunctionTreeModel::FunctionTreeModel(FunctionTreeView *parent)
    : TreeModel(parent)
    , m_currentChannel(0)
    , m_stageObjects(0)
    , m_fxs(0)
    , m_currentStageObject(0)
    , m_currentFx(0)
    , m_fxHandle(nullptr)
    , m_objectHandle(nullptr)
    , m_paramsChanged(false) {}

//-----------------------------------------------------------------------------

FunctionTreeModel::~FunctionTreeModel() {
  // I must delete items here (not in TreeModel::~TreeModel()).
  // Channel::~Channel() refers to the model, which should be alive.
  setRootItem(0);
  if (m_currentStageObject) m_currentStageObject->release();
  if (m_currentFx) m_currentFx->release();
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::refreshData(TXsheet *xsh) {
  refreshDataImpl(xsh, false);
}

void FunctionTreeModel::refreshReferenceData(TXsheet *xsh) {
  refreshDataImpl(xsh, true);
}

void FunctionTreeModel::refreshDataImpl(TXsheet *xsh, bool referenceMode) {
  if (m_referenceMode != referenceMode && getRootItem()) resetAll();
  m_referenceMode = referenceMode;
  m_activeChannels.clear();
  Channel *currentChannel = m_currentChannel;

  beginRefresh();
  {
    if (!getRootItem()) {
      setRootItem(new ChannelGroup("Root"));

      if (xsh) {
        getRootItem()->appendChild(m_stageObjects =
                                       new ChannelGroup(tr("Stage")));
        getRootItem()->appendChild(m_fxs = new ChannelGroup(tr("FX")));

        assert(getRootItem()->getChildCount() == 2);
        assert(getRootItem()->getChild(0) == m_stageObjects);
        assert(getRootItem()->getChild(1) == m_fxs);
      }
    }

    if (xsh) {
      refreshStageObjects(xsh);
      refreshFxs(xsh);
    }

    refreshActiveChannels();
  }
  endRefresh();

  if (m_currentChannel != currentChannel) emit curveSelected(0);
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::refreshStageObjects(TXsheet *xsh) {
  static const int channelIds[TStageObject::T_ChannelCount] = {
      TStageObject::T_X,       TStageObject::T_Y,
      TStageObject::T_Z,       TStageObject::T_SO,
      TStageObject::T_Path,    TStageObject::T_Angle,
      TStageObject::T_RotX,    TStageObject::T_RotY,
      TStageObject::T_ScaleX,  TStageObject::T_ScaleY,
      TStageObject::T_Scale,   TStageObject::T_ShearX,
      TStageObject::T_ShearY,  TStageObject::T_FocusZ,
      TStageObject::T_Aperture, TStageObject::T_RotationX, TStageObject::T_RotationY, TStageObject::T_ScaleZ, TStageObject::T_CenterZ};

  // Retrieve all (not-empty) root stage objects, and add them in the tree model
  QList<TreeModel::Item *> newItems;
  TStageObjectTree *ptree = xsh->getStageObjectTree();

  int i, iCount = ptree->getStageObjectCount();
  for (i = 0; i < iCount; ++i) {
    TStageObject *pegbar = ptree->getStageObject(i);
    TStageObjectId id    = pegbar->getId();
    if (!m_referenceMode && id.isColumn() && xsh->isColumnEmpty(id.getIndex()))
      continue;

    newItems.push_back(new StageObjectChannelGroup(pegbar));
  }

  /*--- newItemsの中で、これまでのChildrenに無いものだけ
  m_stageObjectsの子に追加。既に有るものはnewChildrenから除外---*/
  m_stageObjects->setChildren(newItems);

  // Add channels to the NEW stage entries (see the above call to setChildren())
  iCount = newItems.size();
  for (i = 0; i < iCount; ++i) {
    StageObjectChannelGroup *pegbarItem =
        dynamic_cast<StageObjectChannelGroup *>(newItems[i]);

    TStageObject *stageObject = pegbarItem->getStageObject();

    // Add the standard stage object channels
    int j, jCount = TStageObject::T_ChannelCount;
    // making each channel of pegbar
    for (j = 0; j < jCount; ++j) {
      // Cameras ignore the 3D tilt channels (see
      // TStageObject::computeLocalPlacement()), so do not list them
      if (!m_referenceMode && stageObject->getId().isCamera() &&
          (channelIds[j] == TStageObject::T_RotX ||
           channelIds[j] == TStageObject::T_RotY))
        continue;
      // Only cameras have a focus and an aperture
      if (!stageObject->getId().isCamera() &&
          (channelIds[j] == TStageObject::T_FocusZ ||
           channelIds[j] == TStageObject::T_Aperture))
        continue;
      if (TStageObject::isAMChannel((TStageObject::Channel)channelIds[j]) &&
          !stageObject->is3DTransformEnabled())
        continue;
      TDoubleParam *param =
          stageObject->getParam((TStageObject::Channel)channelIds[j]);
      Channel *channel = new Channel(this, param);

      pegbarItem->appendChild(channel);
      channel->setChannelGroup(pegbarItem);
    }

    // Sound columns also have an animatable volume
    TStageObjectId id = stageObject->getId();
    if (id.isColumn()) {
      TXshColumn *column = xsh->getColumn(id.getIndex());
      if (TXshSoundColumn *soundColumn =
              column ? column->getSoundColumn() : nullptr) {
        Channel *channel = new Channel(this, soundColumn->getVolumeCurve());
        pegbarItem->appendChild(channel);
        channel->setChannelGroup(pegbarItem);
      }
    }

    pegbarItem->applyShowFilter();
  }

  // As plastic deformations are stored in stage objects, refresh them if
  // necessary
  refreshPlasticDeformations();

  // The same holds for the offset layers
  refreshOffsetLayers();
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::refreshOffsetLayers() {
  // Refresh ALL stage object items (including OLD ones)
  int i, iCount = m_stageObjects->getChildCount();
  for (i = 0; i < iCount; ++i) {
    StageObjectChannelGroup *stageItem =
        static_cast<StageObjectChannelGroup *>(m_stageObjects->getChild(i));

    TStageObject *stageObject                     = stageItem->getStageObject();
    FunctionTreeModel::ChannelGroup *&offsetGroup = stageItem->m_offsetGroup;

    if (!stageObject->hasOffsetLayers() && !offsetGroup) continue;

    if (!offsetGroup) {
      // Add a group, just under the stage object
      offsetGroup = new ChannelGroup(tr("Offset Layers"));
      stageItem->appendChild(offsetGroup);
    }

    // Prepare the channels of each layer, as "<layer>/<channel>". Channels
    // already in the group (found by their curve) are reused by setChildren().
    QList<TreeModel::Item *> offsetItems;
    for (int l = 0; l < stageObject->getOffsetLayerCount(); ++l) {
      const TStageObject::OffsetLayer &layer = stageObject->getOffsetLayer(l);

      std::vector<TDoubleParam *> params;
      params.push_back(layer.m_weight.getPointer());
      for (int c = 0; c < TStageObject::T_ChannelCount; ++c) {
        // Cameras ignore the 3D tilt channels, as for the base ones
        if (!m_referenceMode && stageObject->getId().isCamera() &&
            (c == TStageObject::T_RotX || c == TStageObject::T_RotY))
          continue;
        if (layer.m_channels[c])
          params.push_back(layer.m_channels[c].getPointer());
      }

      for (TDoubleParam *param : params) {
        Channel *channel = new Channel(this, param);
        channel->setChannelGroup(stageItem);
        offsetItems.push_back(channel);
      }
    }

    if (offsetItems.empty()) offsetGroup->setIsOpen(false);

    offsetGroup->setChildren(offsetItems);
    offsetGroup->setShowFilter(stageItem->getShowFilter());
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::refreshFxs(TXsheet *xsh) {
  std::vector<TFx *> fxs;
  xsh->getFxDag()->getFxs(fxs);
  for (int i = 0; i < xsh->getColumnCount(); i++) {
    // The level columns that use the time remap or the Color Effect list
    // their curves
    TXshLevelColumn *lc = dynamic_cast<TXshLevelColumn *>(xsh->getColumn(i));
    if (lc && (m_referenceMode || lc->isTimeRemapUsed() || lc->isColorEffectUsed()))
      fxs.push_back(lc->getLevelColumnFx());

    TXshZeraryFxColumn *zc =
        dynamic_cast<TXshZeraryFxColumn *>(xsh->getColumn(i));
    if (!zc) continue;
    fxs.push_back(zc->getZeraryColumnFx()->getZeraryFx());
  }

  // sort items by fxId
  for (int j = 1; j < (int)fxs.size(); j++) {
    int index = j;
    while (index > 0 &&
           QString::localeAwareCompare(
               QString::fromStdWString(fxGroupId(fxs[index - 1])),
               QString::fromStdWString(fxGroupId(fxs[index]))) > 0) {
      std::swap(fxs[index - 1], fxs[index]);
      index = index - 1;
    }
  }

  QList<TreeModel::Item *> newItems;
  int i;
  for (i = 0; i < (int)fxs.size(); i++) {
    TFx *fx = fxs[i];
    if (!fx) continue;
    TParamContainer *params = fx->getParams();
    bool hasChannel         = false;
    int j;
    for (j = 0; j < params->getParamCount(); j++)
      if (0 != dynamic_cast<TDoubleParam *>(params->getParam(j)) ||
          0 != dynamic_cast<TPointParam *>(params->getParam(j)) ||
          0 != dynamic_cast<TRangeParam *>(params->getParam(j)) ||
          0 != dynamic_cast<TPixelParam *>(params->getParam(j)) ||
          (m_referenceMode && dynamic_cast<TParamSet *>(params->getParam(j)))) {
        hasChannel = true;
        break;
      }
    if (hasChannel) newItems.push_back(new FxChannelGroup(fxs[i], m_referenceMode));
  }
  m_fxs->setChildren(newItems);
  // Add channels to new fxs (only for those actually added: see setChildren())

  for (i = 0; i < (int)newItems.size(); i++) {
    TreeModel::Item *item  = newItems[i];
    FxChannelGroup *fxItem = dynamic_cast<FxChannelGroup *>(item);
    assert(fxItem);
    if (!fxItem) continue;
    TFx *fx = fxItem->getFx();
    assert(fx);
    if (!fx) continue;
    TMacroFx *macroFx = dynamic_cast<TMacroFx *>(fx);
    if (macroFx) {
      const std::vector<TFxP> &macroFxs = macroFx->getFxs();
      int j;
      for (j = 0; j < (int)macroFxs.size(); j++) {
        TParamContainer *params = macroFxs[j]->getParams();
        addChannels(macroFxs[j].getPointer(), fxItem, params);
      }
    } else {
      TParamContainer *params = fx->getParams();
      addChannels(fx, fxItem, params);
    }
    fxItem->applyShowFilter();
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::refreshPlasticDeformations() {
  // Refresh ALL stage object items (including OLD ones)
  int i, iCount = m_stageObjects->getChildCount();
  for (i = 0; i < iCount; ++i) {
    // Add the eventual Plastic channels group
    StageObjectChannelGroup *stageItem =
        static_cast<StageObjectChannelGroup *>(m_stageObjects->getChild(i));

    TStageObject *stageObject = stageItem->getStageObject();

    const PlasticSkeletonDeformationP &sd =
        stageObject->getPlasticSkeletonDeformation();
    FunctionTreeModel::ChannelGroup *&plasticGroup = stageItem->m_plasticGroup;

    if (sd || plasticGroup) {
      if (!plasticGroup) {
        // Add a group
        plasticGroup = new ChannelGroup(tr("Plastic Skeleton"));
        stageItem->appendChild(plasticGroup);
      }

      // Prepare each vertex deformation
      QList<TreeModel::Item *> plasticItems;

      if (sd) {
        SkD::vd_iterator vdt, vdEnd;
        sd->vertexDeformations(vdt, vdEnd);

        for (; vdt != vdEnd; ++vdt) {
          const QString *str = (*vdt).first;

          QList<TreeModel::Item *>::iterator it =
              std::lower_bound(plasticItems.begin(), plasticItems.end(), *str,
                               SkVDChannelGroup::compareStr);

          plasticItems.insert(it, new SkVDChannelGroup(str, stageItem));
        }

        // Add the channel corresponding to the skeleton id
        {
          Channel *skelIdsChannel =
              new Channel(this, sd->skeletonIdsParam().getPointer());

          plasticItems.insert(plasticItems.begin(), skelIdsChannel);
          skelIdsChannel->setChannelGroup(plasticGroup);
        }
      }

      if (plasticItems.empty()) plasticGroup->setIsOpen(false);

      // Add the vertex deformations group (this needs to be done BEFORE adding
      // the actual
      // channels, seemingly due to a limitation in the TreeModel
      // implementation)
      plasticGroup->setChildren(plasticItems);

      for (int child = 0; child < plasticGroup->getChildCount(); ++child) {
        auto *vxGroup =
            dynamic_cast<SkVDChannelGroup *>(plasticGroup->getChild(child));
        if (!vxGroup) continue;

        const auto &name = vxGroup->getLongName();
        auto *skvd       = sd->vertexDeformation(name);
        bool root = false, bone = false;
        if (sd->isSpatial()) {
          SkD::vx_iterator vertex, end;
          sd->vdSkeletonVertices(name, vertex, end);
          for (; vertex != end; ++vertex) {
            const auto &entry = *vertex;
            const bool isRoot =
                sd->skeleton(entry.first)->vertex(entry.second).parent() < 0;
            root |= isRoot;
            bone |= !isRoot;
          }
        }

        QList<TreeModel::Item *> channels;
        for (int k = 0; k < skvd->paramCount(); ++k) {
          if (sd->isSpatial() &&
              (k == SkVD::SO || (k >= SkVD::ROOT_X ? !root : !bone)))
            continue;
          auto *channel = new Channel(this, skvd->m_params[k].getPointer());
          channel->setChannelGroup(vxGroup);
          channels.push_back(channel);
        }
        vxGroup->setChildren(channels);
        vxGroup->applyShowFilter();
      }

      plasticGroup->applyShowFilter();
    }
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::addParameter(ChannelGroup *group,
                                     const std::string &prefixString,
                                     const std::wstring &fxId, TParam *param) {
  if (TDoubleParam *dp = dynamic_cast<TDoubleParam *>(param)) {
    Channel *channel = new Channel(this, dp, prefixString, fxId);

    group->appendChild(channel);
    channel->setChannelGroup(group);
  } else if (param->getName() == "materialColors" && dynamic_cast<TParamSet *>(param)) {
    std::string name = prefixString + param->getName();
    auto *materials = new ParamChannelGroup(param, fxId, name);
    group->appendChild(materials);
    materials->refresh();
  } else if (dynamic_cast<TPointParam *>(param) ||
             dynamic_cast<TRangeParam *>(param) ||
             dynamic_cast<TPixelParam *>(param)) {
    TParamSet *paramSet = dynamic_cast<TParamSet *>(param);
    assert(paramSet);

    std::string paramName = prefixString + param->getName();

    ChannelGroup *paramChannel = new ParamChannelGroup(param, fxId, paramName);
    group->appendChild(paramChannel);

    TPixelParam *pixParam = dynamic_cast<TPixelParam *>(param);

    int p, paramCount = paramSet->getParamCount();
    for (p = 0; p != paramCount; ++p) {
      TDoubleParam *dp =
          dynamic_cast<TDoubleParam *>(paramSet->getParam(p).getPointer());
      if (!dp ||
          (pixParam && !pixParam->isMatteEnabled() && p == paramCount - 1))
        continue;

      Channel *channel = new Channel(this, dp, "", fxId);

      paramChannel->appendChild(channel);
      channel->setChannelGroup(group);
    }
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::addReferenceParameter(
    ChannelGroup *group, const std::wstring &fxId, TParam *param,
    const std::string &path) {
  if (auto *curve = dynamic_cast<TDoubleParam *>(param)) {
    auto *channel = new Channel(this, curve, "", fxId);
    channel->setReferencePath(
        fxId.empty() ? path : QString::fromStdWString(fxId).toStdString() + "." + path);
    group->appendChild(channel);
    channel->setChannelGroup(group);
  } else if (auto *set = dynamic_cast<TParamSet *>(param)) {
    // Registered component names can differ from the parameter object's name,
    // and multiple sets commonly use the same leaf names (Red, Alpha, ...).
    for (int index = 0; index < set->getParamCount(); ++index)
      addReferenceParameter(group, fxId, set->getParam(index).getPointer(),
                            path + "." + set->getParamName(index));
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::addChannels(TFx *fx, ChannelGroup *groupItem,
                                    TParamContainer *params) {
  FxChannelGroup *fxItem = static_cast<FxChannelGroup *>(groupItem);

  std::wstring fxId = L"";
  TMacroFx *macro   = dynamic_cast<TMacroFx *>(fxItem->getFx());
  if (macro) fxId = fx->getFxId();

  const std::string &paramNamePref = fx->getFxType() + ".";

  int p, pCount = params->getParamCount();
  for (p = 0; p != pCount; ++p) {
    // hidden parameter are not displayed in the tree
    if (!m_referenceMode && params->isParamHidden(p)) continue;
    if (m_referenceMode)
      addReferenceParameter(fxItem, fxId, params->getParam(p),
                            params->getParamName(p));
    else
      addParameter(fxItem, paramNamePref, fxId, params->getParam(p));
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::addActiveChannels(TreeModel::Item *item) {
  assert(item);

  if (Channel *channel = dynamic_cast<Channel *>(item)) {
    if (channel->isActive()) m_activeChannels.push_back(channel);
  } else
    for (int i = 0; i < item->getChildCount(); i++)
      addActiveChannels(item->getChild(i));
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::refreshActiveChannels() {
  m_activeChannels.clear();
  if (getRootItem()) addActiveChannels(getRootItem());
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::onChannelDestroyed(Channel *channel) {
  if (channel == m_currentChannel) m_currentChannel = 0;
}

//-----------------------------------------------------------------------------

FunctionTreeModel::Channel *FunctionTreeModel::getActiveChannel(
    int index) const {
  if (index < 0 || index >= (int)m_activeChannels.size())
    return 0;
  else
    return m_activeChannels[index];
}

//-----------------------------------------------------------------------------

int FunctionTreeModel::getColumnIndexByCurve(TDoubleParam *param) const {
  for (int i = 0; i < (int)m_activeChannels.size(); i++) {
    if (m_activeChannels[i]->getParam() == param) return i;
  }
  return -1;
}

//-----------------------------------------------------------------------------

namespace {

FunctionTreeModel::Channel *findChannelByCurve(TreeModel::Item *item,
                                               const TDoubleParam *param) {
  for (int i = 0; i < item->getChildCount(); i++) {
    TreeModel::Item *child = item->getChild(i);
    FunctionTreeModel::Channel *channel =
        dynamic_cast<FunctionTreeModel::Channel *>(child);
    if (channel) {
      if (channel->getParam() == param) return channel;
    } else if (FunctionTreeModel::Channel *found =
                   findChannelByCurve(child, param))
      return found;
  }
  return 0;
}

}  // namespace

FunctionTreeModel::Channel *FunctionTreeModel::findStageObjectChannel(
    const TDoubleParam *param) const {
  return param ? findChannelByCurve(m_stageObjects, param) : 0;
}

//-----------------------------------------------------------------------------

FunctionTreeModel::ChannelGroup *FunctionTreeModel::getStageObjectChannel(
    int index) const {
  if (index < 0 || index >= (int)m_stageObjects->getChildCount())
    return 0;
  else
    return dynamic_cast<FunctionTreeModel::ChannelGroup *>(
        m_stageObjects->getChild(index));
}

//-----------------------------------------------------------------------------

FunctionTreeModel::ChannelGroup *FunctionTreeModel::getFxChannel(
    int index) const {
  if (index < 0 || index >= (int)m_fxs->getChildCount())
    return 0;
  else
    return dynamic_cast<FunctionTreeModel::ChannelGroup *>(
        m_fxs->getChild(index));
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::onChange(const TParamChange &tpc) {
  // Reference-only models have no view to repaint. In particular, a temporary
  // paste model must not enqueue a GUI notification that outlives that model.
  if (m_referenceMode) return;
  if (!m_paramsChanged) {
    m_paramsChanged = true;

    struct Func final : public TFunctorInvoker::BaseFunctor {
      QPointer<FunctionTreeModel> m_obj;
      // Use a copy of 'TParamChange' since callers declare
      // and free this value on the stack,
      // so we can't ensure its valid later on when the notifier executes.
      const TParamChange m_tpc;

      Func(FunctionTreeModel *obj, const TParamChange *tpc)
          : m_obj(obj), m_tpc(*tpc) {}
      void operator()() override {
        // Editors and temporary models may close before the queued update.
        if (m_obj) m_obj->onParamChange(m_tpc.m_dragging);
      }
    };

    QMetaObject::invokeMethod(TFunctorInvoker::instance(), "invoke",
                              Qt::QueuedConnection,
                              Q_ARG(void *, new Func(this, &tpc)));
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::onParamChange(bool isDragging) {
  m_paramsChanged = false;

  emit curveChanged(isDragging);
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::resetAll() {
  beginResetModel();
  m_activeChannels.clear();

  TreeModel::Item *root_item = getRootItem();
  setRootItem_NoFree(NULL);

  m_keyTracks.clear();
  m_stageObjects = 0;
  m_fxs          = 0;

  beginRefresh();
  refreshActiveChannels();
  endRefresh();

  // postpone until after refresh,
  // since its members are used for reference.
  delete root_item;

  m_currentChannel = 0;

  endResetModel();
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::setCurrentStageObject(TStageObject *obj) {
  if (obj == m_currentStageObject) return;
  if (obj) obj->addRef();
  if (m_currentStageObject) m_currentStageObject->release();
  m_currentStageObject = obj;
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::setCurrentFx(TFx *fx) {
  TZeraryColumnFx *zcfx = dynamic_cast<TZeraryColumnFx *>(fx);
  if (zcfx) fx = zcfx->getZeraryFx();
  if (fx != m_currentFx) {
    if (fx) fx->addRef();
    if (m_currentFx) m_currentFx->release();
    m_currentFx = fx;
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::applyShowFilters() {
  // WARNING: This is implemented BAD - notice that the get*() functions below
  //          DO NOT ACTUALLY RETURN CHANNELS, but rather the child
  //          ChannelGROUPS!
  //
  //          This means that these show filters are presumably applied only to
  //          the FIRST LEVEL OF PARAMETERS...!

  if (m_stageObjects) {
    int so, soCount = m_stageObjects->getChildCount();
    for (so = 0; so != soCount; ++so)
      getStageObjectChannel(so)->applyShowFilter();
  }

  if (m_fxs) {
    int fx, fxCount = m_fxs->getChildCount();
    for (fx = 0; fx != fxCount; ++fx) getFxChannel(fx)->applyShowFilter();
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeModel::addParameter(TParam *parameter,
                                     const TFilePath &folder) {
  struct locals {
    static void locateExistingRoot(ChannelGroup *&root, TFilePath &fp) {
      std::wstring firstName;
      TFilePath tempFp;

      while (!fp.isEmpty()) {
        // Get the path's first name
        fp.split(firstName, tempFp);

        // Search a matching channel group in root's children
        int c, cCount = root->getChildCount();
        for (c = 0; c != cCount; ++c) {
          if (ChannelGroup *group =
                  dynamic_cast<ChannelGroup *>(root->getChild(c))) {
            if (group->getShortName().toStdWString() == firstName) {
              root = group, fp = tempFp;
              break;
            }
          }
        }

        if (c == cCount) break;
      }
    }

    static void addFolders(ChannelGroup *&group, TFilePath &fp) {
      std::wstring firstName;
      TFilePath tempFp;

      while (!fp.isEmpty()) {
        fp.split(firstName, tempFp);

        ChannelGroup *newGroup =
            new ChannelGroup(QString::fromStdWString(firstName));
        group->appendChild(newGroup);

        group = newGroup, fp = tempFp;
      }
    }
  };  // locals

  // Search for the furthest existing channel group chain leading to our folder
  ChannelGroup *group = static_cast<ChannelGroup *>(getRootItem());
  assert(group);

  TFilePath path = folder;
  locals::locateExistingRoot(group, path);

  // If the chain interrupts prematurely, create new groups up to the required
  // folder
  if (!path.isEmpty()) locals::addFolders(group, path);

  assert(path.isEmpty());

  // Add the parameter to the last group
  addParameter(group, "", L"", parameter);
}

FunctionTreeModel::Channel *FunctionTreeModel::addEditorCurves(
    const QString &folder, const QString &name,
    const std::vector<TDoubleParamP> &curves, bool activate) {
  auto *root = getRootItem();
  if (!root || curves.empty()) return nullptr;

  beginRefresh();
  ChannelGroup *category = nullptr;
  for (int i = 2; i < root->getChildCount(); ++i) {
    auto *group = dynamic_cast<ChannelGroup *>(root->getChild(i));
    if (group && group->getShortName() == folder) {
      category = group;
      break;
    }
  }
  if (!category) {
    category = new ChannelGroup(folder);
    root->appendChild(category);
  }
  auto *group = category;
  if (!name.isEmpty()) {
    group = new ChannelGroup(name);
    category->appendChild(group);
  }
  std::vector<Channel *> channels;
  for (const auto &curve : curves) {
    auto *channel = new Channel(this, curve.getPointer());
    channel->setChannelGroup(group);
    channel->setEditorCurve();
    group->appendChild(channel);
    channels.push_back(channel);
  }
  endRefresh();

  setExpandedItem(category->createIndex(), true);
  setExpandedItem(group->createIndex(), true);
  // Show a single component initially so overlapping axes can be identified
  // and switched on individually.
  if (activate) channels.front()->setIsCurrent(true);
  return channels.front();
}

FunctionTreeModel::Channel *FunctionTreeModel::addKeyTrack(
    const QString &id, const QString &folder, const QString &name,
    const QStringList &components, std::shared_ptr<FunctionKeyTrack> track,
    bool activate) {
  for (auto &entry : m_keyTracks) {
    if (entry.id != id) continue;
    auto *channel = entry.firstChannel;
    auto *group   = channel->getChannelGroup();
    setExpandedItem(group->getParent()->createIndex(), true);
    setExpandedItem(group->createIndex(), true);
    if (activate) channel->setIsCurrent(true);
    return channel;
  }

  KeyTrackEntry entry;
  entry.id     = id;
  entry.source = std::move(track);
  for (const auto &component : components) {
    TDoubleParamP curve(new TDoubleParam());
    curve->setName(component.toStdString());
    entry.curves.push_back(curve);
  }
  m_keyTracks.push_back(std::move(entry));
  refreshKeyTracks();
  auto &inserted = m_keyTracks.back();
  inserted.firstChannel =
      addEditorCurves(folder, name, inserted.curves, activate);
  if (inserted.firstChannel) {
    auto *group = inserted.firstChannel->getChannelGroup();
    group->setKeyTrack(inserted.source);
    group->setSourceAvailable(inserted.displayed.available);
  }
  return inserted.firstChannel;
}

std::shared_ptr<FunctionKeyTrack> FunctionTreeModel::keyTrack(
    TDoubleParam *curve, int *component) const {
  for (const auto &entry : m_keyTracks) {
    for (int i = 0; i < int(entry.curves.size()); ++i) {
      if (entry.curves[i].getPointer() != curve) continue;
      if (component) *component = i;
      return entry.source;
    }
  }
  return {};
}

double FunctionTreeModel::valueAt(TDoubleParam *curve, double frame) const {
  int component;
  if (auto track = keyTrack(curve, &component))
    if (auto value = track->valueAt(component, frame)) return *value;
  return curve->getValue(frame);
}

bool FunctionTreeModel::refreshKeyTracks() {
  bool changed = false;
  for (auto &entry : m_keyTracks) {
    auto snapshot = entry.source->read();
    if (entry.initialized && snapshot == entry.displayed) continue;
    entry.initialized = true;
    entry.displayed   = std::move(snapshot);
    changed           = true;
    if (entry.firstChannel)
      entry.firstChannel->getChannelGroup()->setSourceAvailable(
          entry.displayed.available);

    for (int i = 0; i < int(entry.curves.size()); ++i) {
      const auto &curve = entry.curves[i];
      TDoubleParam display(entry.displayed.defaults[i]);
      display.setName(curve->getName());
      for (const auto &[frame, values] : entry.displayed.keys) {
        TDoubleKeyframe key(frame, values[i]);
        const auto options = entry.displayed.interpolation.find(frame);
        key.m_type         = options != entry.displayed.interpolation.end() &&
                             options->second.timing ==
                                 TPaletteKeyInterpolation::Timing::Hold
                                 ? TDoubleKeyframe::Constant
                                 : TDoubleKeyframe::Linear;
        key.m_prevType     = TDoubleKeyframe::Linear;
        display.setKeyframe(key);
      }
      curve->copy(&display);
    }
  }
  return changed;
}

//=============================================================================
//
// FunctionTreeView
//
//-----------------------------------------------------------------------------

FunctionTreeView::FunctionTreeView(FunctionViewer *parent)
    : TreeView(parent)
    , m_scenePath()
    , m_clickedItem(0)
    , m_draggingChannel(0)
    , m_viewer(parent)
    , m_xshHandle(nullptr) {
  assert(parent);

  setModel(new FunctionTreeModel(this));

  setObjectName("FunctionEditorTree");
  setSelectionMode(QAbstractItemView::NoSelection);

  connect(this, SIGNAL(pressed(const QModelIndex &)), this,
          SLOT(onActivated(const QModelIndex &)));

  setFocusPolicy(Qt::NoFocus);
  setIndentation(14);
  setAlternatingRowColors(true);
  connect(model(), &QAbstractItemModel::layoutChanged, this,
          &FunctionTreeView::refreshSearch);
}

QList<FunctionTreeModel::Channel *> FunctionTreeView::channels() const {
  QList<FunctionTreeModel::Channel *> result;
  std::function<void(const QModelIndex &)> visit = [&](const QModelIndex &p) {
    for (int r = 0; r < model()->rowCount(p); ++r) {
      QModelIndex i = model()->index(r, 0, p);
      auto *item = static_cast<TreeModel::Item *>(i.internalPointer());
      if (auto *channel = dynamic_cast<FunctionTreeModel::Channel *>(item))
        result.append(channel);
      visit(i);
    }
  };
  visit(QModelIndex());
  return result;
}

bool FunctionTreeView::applySearch(const QModelIndex &parent,
                                   const QString &ancestor) {
  bool any = false;
  for (int r = 0; r < model()->rowCount(parent); ++r) {
    QModelIndex index = model()->index(r, 0, parent);
    auto *item = static_cast<TreeModel::Item *>(index.internalPointer());
    auto *channel = dynamic_cast<FunctionTreeModel::Channel *>(item);
    QString names = ancestor + " " + index.data().toString();
    if (channel) names += " " + channel->getExprRefName();
    bool match = names.contains(m_searchText, Qt::CaseInsensitive);
    if (channel) {
      match = match && !channel->isHidden();
    } else {
      if (!m_searchExpansion.contains(index))
        m_searchExpansion.insert(index, isExpanded(index));
      match = applySearch(index, names) || match;
      if (!m_searchText.isEmpty() && match) setExpanded(index, true);
    }
    setRowHidden(r, parent, !match);
    any = any || match;
  }
  return any;
}

void FunctionTreeView::setSearchText(const QString &text) {
  m_searchText = text.trimmed();
  refreshSearch();
}

void FunctionTreeView::refreshSearch() {
  if (m_applyingSearch) return;
  m_applyingSearch = true;
  applySearch(QModelIndex(), QString());
  if (m_searchText.isEmpty()) {
    for (auto it = m_searchExpansion.cbegin(); it != m_searchExpansion.cend(); ++it)
      if (it.key().isValid()) setExpanded(it.key(), it.value());
    m_searchExpansion.clear();
  }
  m_applyingSearch = false;
}

//-----------------------------------------------------------------------------

void FunctionTreeView::onActivated(const QModelIndex &index) {
  enum {
    NO_CHANNELS       = 0x0,
    ACTIVE_CHANNELS   = 0x1,
    INACTIVE_CHANNELS = 0x2,
    HAS_CHANNELS      = ACTIVE_CHANNELS | INACTIVE_CHANNELS
  };

  if (!index.isValid()) return;

  FunctionTreeModel *ftModel = (FunctionTreeModel *)model();
  if (!ftModel) return;

  std::vector<FunctionTreeModel::Channel *> childChannels;
  std::vector<FunctionTreeModel::ChannelGroup *> channelGroups;

  // Scan for already active children - to decide whether to activate or
  // deactivate them
  int activeFlag = NO_CHANNELS;

  TreeModel::Item *item =
      static_cast<TreeModel::Item *>(index.internalPointer());
  if (item) {
    int c, cCount = item->getChildCount();
    for (c = 0; c != cCount; ++c) {
      FunctionTreeModel::Channel *channel =
          dynamic_cast<FunctionTreeModel::Channel *>(item->getChild(c));

      if (!channel) {
        FunctionTreeModel::ChannelGroup *channelGroup =
            dynamic_cast<FunctionTreeModel::ChannelGroup *>(item->getChild(c));
        if (!channelGroup) continue;
        channelGroups.push_back(channelGroup);
        continue;
      }
      if (channel->isHidden()) continue;

      childChannels.push_back(channel);

      activeFlag |= (channel->isActive() ? ACTIVE_CHANNELS : INACTIVE_CHANNELS);
    }
  }

  // Open the item (ie show children) if it was closed AND not all its children
  // were active
  bool someInactiveChannels = (activeFlag != ACTIVE_CHANNELS);

  if (someInactiveChannels && !isExpanded(index)) {
    setExpanded(index, true);
    ftModel->onExpanded(index);
  }

  if (item) {
    if (!childChannels.empty()) {
      // Activate child channels if there is some inactive channel - deactivate
      // otherwise
      int c, cCount = childChannels.size();
      for (c = 0; c != cCount; ++c)
        childChannels[c]->setIsActive(someInactiveChannels);

      for (int i = 0; i < (int)channelGroups.size(); i++)
        channelGroups[i]->setChildrenAllActive(someInactiveChannels);

      update();
    } else {
      // There was no child channel. Try to activate children groups.
      int c, cCount = item->getChildCount();
      for (c = 0; c != cCount; ++c)
        onActivated(item->getChild(c)->createIndex());
    }
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeView::onClick(TreeModel::Item *item, const QPoint &itemPos,
                               QMouseEvent *e) {
  m_draggingChannel = 0;
  FunctionTreeModel::Channel *channel =
      dynamic_cast<FunctionTreeModel::Channel *>(item);
  FxChannelGroup *fxChannelGroup = dynamic_cast<FxChannelGroup *>(item);
  StageObjectChannelGroup *stageObjectChannelGroup =
      dynamic_cast<StageObjectChannelGroup *>(item);

  m_clickedItem = channel;

  if (channel) {
    fxChannelGroup = dynamic_cast<FxChannelGroup *>(channel->getParent());
    stageObjectChannelGroup =
        dynamic_cast<StageObjectChannelGroup *>(channel->getParent());

    int x = itemPos.x();
    if (x >= 20)
      channel->setIsCurrent(true);
    else if (0 <= x && x < 20) {
      channel->setIsActive(
          (e->button() == Qt::RightButton) ? true : !channel->isActive());
      update();
    }
  }

  if (fxChannelGroup) {
    TFx *fx = fxChannelGroup->getFx();
    emit switchCurrentFx(fx);
  }

  if (stageObjectChannelGroup) {
    TStageObject *obj = stageObjectChannelGroup->getStageObject();
    emit switchCurrentObject(obj);
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeView::onMidClick(TreeModel::Item *item, const QPoint &itemPos,
                                  QMouseEvent *e) {
  FunctionTreeModel::Channel *channel =
      dynamic_cast<FunctionTreeModel::Channel *>(item);
  if (channel && e->button() == Qt::MiddleButton) {
    m_draggingChannel   = channel;
    m_dragStartPosition = e->pos();
  } else
    m_draggingChannel = 0;
}

//-----------------------------------------------------------------------------

void FunctionTreeView::onDrag(TreeModel::Item *item, const QPoint &itemPos,
                              QMouseEvent *e) {
  // middle drag of the channel item can retrieve expression name
  if ((e->buttons() & Qt::MiddleButton) && m_draggingChannel &&
      (e->pos() - m_dragStartPosition).manhattanLength() >=
          QApplication::startDragDistance()) {
    QDrag *drag         = new QDrag(this);
    QMimeData *mimeData = new QMimeData;
    mimeData->setText(m_draggingChannel->getExprRefName());
    drag->setMimeData(mimeData);
    static const QPixmap cursorPixmap(":Resources/dragcursor_exp_text.png");
    drag->setDragCursor(cursorPixmap, Qt::MoveAction);
    Qt::DropAction dropAction = drag->exec();
    return;
  }

  FunctionTreeModel::Channel *channel =
      dynamic_cast<FunctionTreeModel::Channel *>(item);
  if (!channel || !m_clickedItem) return;

  // i0: item under the current cursor position
  // i1: clicked item
  QModelIndex i0 = channel->createIndex(), i1 = m_clickedItem->createIndex();
  if (!i0.isValid() || !i1.isValid() || i0.parent() != i1.parent()) return;

  if (i0.row() > i1.row()) std::swap(i0, i1);

  FunctionTreeModel *md = static_cast<FunctionTreeModel *>(model());

  bool active = m_clickedItem->isActive();

  for (int row = i0.row(); row <= i1.row(); ++row) {
    if (isRowHidden(row, i0.parent())) continue;

    QModelIndex index = md->index(row, 0, i0.parent());

    TreeModel::Item *chItem =
        static_cast<TreeModel::Item *>(index.internalPointer());
    FunctionTreeModel::Channel *ch =
        dynamic_cast<FunctionTreeModel::Channel *>(chItem);

    if (ch && ch->isActive() != active) {
      ch->setIsActive(active);
      update();
    }
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeView::onRelease() { m_clickedItem = 0; }

//-----------------------------------------------------------------------------

void FunctionTreeView::openContextMenu(TreeModel::Item *item,
                                       const QPoint &globalPos) {
  if (FunctionTreeModel::Channel *channel =
          dynamic_cast<FunctionTreeModel::Channel *>(item))
    openContextMenu(channel, globalPos);
  else if (FunctionTreeModel::ChannelGroup *group =
               dynamic_cast<FunctionTreeModel::ChannelGroup *>(item))
    openContextMenu(group, globalPos);
}

//-----------------------------------------------------------------------------

void FunctionTreeView::openContextMenu(FunctionTreeModel::Channel *channel,
                                       const QPoint &globalPos) {
  assert(channel);

  if (!m_viewer) return;

  QMenu menu;

  TDoubleParamP curveRef(channel->getParam());
  auto *curve = curveRef.getPointer();
  auto *model = static_cast<FunctionTreeModel *>(this->model());
  if (auto track = model->keyTrack(curve)) {
    track->addInterpolationActions(menu, m_viewer->currentFrame());
    if (!menu.isEmpty()) menu.exec(globalPos);
    return;
  }

  QAction saveCurveAction(tr("Save Curve"), 0);
  QAction loadCurveAction(tr("Load Curve"), 0);
  QAction exportDataAction(tr("Export Data"), 0);
  QAction applyCurveAction(tr("Apply Open Curve…"), 0);
  QAction reloadCurveAction(tr("Reload from Source…"), 0);
  TDoubleParamP curveRef(channel->getParam());
  auto *curve     = curveRef.getPointer();
  const auto name = channel->getLongName().toStdString();
  menu.addAction(&saveCurveAction);
  auto *model          = static_cast<FunctionTreeModel *>(this->model());
  auto track           = model->keyTrack(curve);
  const bool curveFile = m_viewer->isCurveFile(curve);
  if (!track && !curveFile) {
    menu.addAction(&loadCurveAction);
    if (m_viewer->hasCurveFiles()) menu.addAction(&applyCurveAction);
  }
  if (curveFile || (track && track->canReload()))
    menu.addAction(&reloadCurveAction);
  menu.addAction(&exportDataAction);

  QAction *action = menu.exec(globalPos);

  if (action == &saveCurveAction)
    m_viewer->emitIoCurve((int)FunctionViewer::eSaveCurve, curve, "");
  else if (action == &loadCurveAction)
    m_viewer->emitIoCurve((int)FunctionViewer::eLoadCurve, curve, "");
  else if (action == &exportDataAction)
    m_viewer->emitIoCurve((int)FunctionViewer::eExportCurve, curve, name);
  else if (action == &applyCurveAction)
    m_viewer->emitIoCurve((int)FunctionViewer::eApplyCurve, curve, name);
  else if (action == &reloadCurveAction) {
    if (track)
      track->reload(this);
    else
      m_viewer->emitIoCurve((int)FunctionViewer::eReloadCurve, curve, name);
  }
}

//-----------------------------------------------------------------------------

void FunctionTreeView::openContextMenu(FunctionTreeModel::ChannelGroup *group,
                                       const QPoint &globalPos) {
  assert(group);

  QMenu menu;

  QAction showAnimateOnly(tr("Show Animated Only"), 0);
  QAction showAll(tr("Show All"), 0);
  menu.addAction(&showAnimateOnly);
  menu.addAction(&showAll);

  // execute menu
  QAction *action = menu.exec(globalPos);

  if (action != &showAll && action != &showAnimateOnly) return;

  FunctionTreeModel::ChannelGroup::ShowFilter showFilter =
      (action == &showAll)
          ? FunctionTreeModel::ChannelGroup::ShowAllChannels
          : FunctionTreeModel::ChannelGroup::ShowAnimatedChannels;

  expand(group->createIndex());
  group->setShowFilter(showFilter);
  refreshSearch();
}

//-----------------------------------------------------------------------------

void FunctionTreeView::updateAll() {
  FunctionTreeModel *functionTreeModel =
      dynamic_cast<FunctionTreeModel *>(model());
  assert(functionTreeModel);

  functionTreeModel->applyShowFilters();
  refreshSearch();
  update();
}

//-----------------------------------------------------------------------------
/*! show all the animated channels when the scene switched
 */
void FunctionTreeView::displayAnimatedChannels() {
  FunctionTreeModel *functionTreeModel =
      dynamic_cast<FunctionTreeModel *>(model());
  assert(functionTreeModel);
  int i;
  for (i = 0; i < functionTreeModel->getStageObjectsChannelCount(); i++)
    functionTreeModel->getStageObjectChannel(i)->displayAnimatedChannels();
  for (i = 0; i < functionTreeModel->getFxsChannelCount(); i++)
    functionTreeModel->getFxChannel(i)->displayAnimatedChannels();
  update();
}

//-----------------------------------------------------------------------------
/*! show all the animated channels when the scene switched
 */
void FunctionTreeModel::ChannelGroup::displayAnimatedChannels() {
  int itemCount = getChildCount();
  int i;

  for (i = 0; i < itemCount; i++) {
    FunctionTreeModel::Channel *channel =
        dynamic_cast<FunctionTreeModel::Channel *>(getChild(i));
    if (!channel) {
      FunctionTreeModel::ChannelGroup *channelGroup =
          dynamic_cast<FunctionTreeModel::ChannelGroup *>(getChild(i));
      if (!channelGroup) continue;

      channelGroup->displayAnimatedChannels();
      continue;
    }
    channel->setIsActive(channel->getParam()->hasKeyframes());
  }
}
