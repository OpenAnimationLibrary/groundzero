

#include "tools/toolhandle.h"
#include "toonz/stage2.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "timage.h"
#include "tenv.h"
#include "tproperty.h"
// #include "tapp.h"
#include "toonzqt/menubarcommand.h"
#include "toonz/preferences.h"
#include <QGuiApplication>
#include <QAction>
#include <QMap>
#include <QDebug>

namespace {
// Keep the existing Hide preference, independently of the Eraser's Delete
// defaults. A level change or temporary navigation must never turn K into E.
TEnv::StringVar lastMaskMode("InknpaintHideLineMode", "Invisible");

TEnumProperty *eraseMode(TTool *tool) {
  if (!tool || tool->getName() != T_Eraser) return nullptr;
  TPropertyGroup *props = tool->getProperties(0);
  return props ? dynamic_cast<TEnumProperty *>(props->getProperty("EraseMode:"))
               : nullptr;
}

QString toolEntry(TTool *tool, const QString &requested) {
  TEnumProperty *mode = eraseMode(tool);
  return mode && mode->getValue() != L"Delete" ? QString(T_HideLine)
                                               : requested;
}

bool selectEraserMode(TTool *tool, const QString &entry) {
  TEnumProperty *mode = eraseMode(tool);
  if (!mode) return false;
  const std::wstring value =
      entry == T_HideLine
          ? (lastMaskMode.getValue() == "Hidden" ? L"Hidden" : L"Invisible")
          : L"Delete";
  if (value == mode->getValue()) return false;
  mode->setValue(value);
  tool->onPropertyChanged(mode->getName());
  return true;
}
}  // namespace

//=============================================================================
// ToolHandle
//-----------------------------------------------------------------------------

ToolHandle::ToolHandle()
    : m_tool(0)
    , m_toolName("")
    , m_toolTargetType(TTool::NoTarget)
    , m_storedToolName("")
    , m_toolIsBusy(false) {
  connect(this, &ToolHandle::toolChanged, this, [this] {
    TEnumProperty *mode = eraseMode(m_tool);
    if (mode && mode->getValue() != L"Delete" &&
        mode->getValueAsString() != lastMaskMode.getValue())
      lastMaskMode = mode->getValueAsString();
  });
}

//-----------------------------------------------------------------------------

ToolHandle::~ToolHandle() {}

//-----------------------------------------------------------------------------

TTool *ToolHandle::getTool() const { return m_tool; }

//-----------------------------------------------------------------------------

void ToolHandle::setTool(QString name) {
  // Resolve the legacy alias first. It is deliberately unbound for full-color
  // raster, so switching levels with a mask active selects the disabled tool.
  TTool *tool = TTool::getTool(name.toStdString(),
                               (TTool::ToolTargetType)m_toolTargetType);
  const QString requested =
      name == T_HideLine && eraseMode(tool) ? QString(T_Eraser) : name;
  const bool toolNameChanged = m_toolName != requested;
  m_oldToolName = m_toolName = requested;
  if (tool == m_tool) {
    // Different requested tools can share the same placeholder instance.
    // Refresh the UI without reactivating an already active tool.
    if (m_tool && (selectEraserMode(m_tool, name) || toolNameChanged))
      emit toolSwitched();
    return;
  }

  if (m_tool) m_tool->onDeactivate();

  // Camera test uses the automatically activated CameraTestTool
  if (name != "T_CameraTest" && CameraTestCheck::instance()->isEnabled())
    CameraTestCheck::instance()->setIsEnabled(false);

  m_tool = tool;

  if (name != T_Hand && CleanupPreviewCheck::instance()->isEnabled()) {
    // When using a tool, you have to exit from cleanup preview mode
    QAction *act = CommandManager::instance()->getAction("MI_CleanupPreview");
    if (act) CommandManager::instance()->execute(act);
  }

  if (m_tool)  // Should always enter
  {
    m_tool->onActivate();
    selectEraserMode(m_tool, name);
    emit toolSwitched();
  }
}

//-----------------------------------------------------------------------------

QString ToolHandle::getToolEntryForRestore() const {
  return toolEntry(m_tool, m_toolName);
}

//-----------------------------------------------------------------------------

void ToolHandle::storeTool() {
  // navigation tools will not be stored
  if (!isViewerNavigationToolSelected()) {
    m_storedToolName = getToolEntryForRestore();
    m_storedToolTime.start();
  }
}

//-----------------------------------------------------------------------------

void ToolHandle::restoreTool() {
  // qDebug() << m_storedToolTime.elapsed();
  // navigation tools will always return to the stored one even if the key press
  // time is short
  if (m_storedToolName != getToolEntryForRestore() && m_storedToolName != "" &&
      (m_storedToolTime.elapsed() >
           Preferences::instance()->getTempToolSwitchTimer() ||
       isViewerNavigationToolSelected())) {
    setTool(m_storedToolName);
  }
}

//-----------------------------------------------------------------------------

bool ToolHandle::isViewerNavigationToolSelected() {
  return m_toolName == T_RotateView || m_toolName == T_ZoomView ||
         m_toolName == T_HandView;
}

//-----------------------------------------------------------------------------

void ToolHandle::setPseudoTool(QString name) {
  QString oldToolName = toolEntry(m_tool, m_oldToolName);
  setTool(name);
  m_oldToolName = oldToolName;
}

//-----------------------------------------------------------------------------

void ToolHandle::unsetPseudoTool() {
  if (m_toolName != m_oldToolName) setTool(m_oldToolName);
}

//-----------------------------------------------------------------------------

void ToolHandle::setToolBusy(bool value) {
  m_toolIsBusy = value;
  if (!m_toolIsBusy) emit toolEditingFinished();
}

//-----------------------------------------------------------------------------

QIcon currentIcon;

static QIcon getCurrentIcon() { return currentIcon; }

//-----------------------------------------------------------------------------

/*
void ToolHandle::changeTool(QAction* action)
{
}
*/

//-----------------------------------------------------------------------------

void ToolHandle::onImageChanged(TImage::Type imageType) {
  TTool::ToolTargetType targetType = TTool::EmptyTarget;

  switch (imageType) {
  case TImage::RASTER:
    targetType = TTool::RasterImage;
    break;
  case TImage::TOONZ_RASTER:
    targetType = TTool::ToonzImage;
    break;
  case TImage::MESH:
    targetType = TTool::MeshImage;
    break;
  case TImage::AM_MODEL:
    targetType = TTool::AMModel;
    break;
  case TImage::META:
    targetType = TTool::MetaImage;
    break;
  case TImage::VECTOR:
    targetType = TTool::VectorImage;
    break;
  default:
    targetType = TTool::EmptyTarget;
    break;
  }

  if (targetType != m_toolTargetType) {
    m_toolTargetType = targetType;
    setTool(getToolEntryForRestore());
  }

  if (m_tool) {
    m_tool->updateMatrix();
    m_tool->onImageChanged();
  }
}

//-----------------------------------------------------------------------------

void ToolHandle::updateMatrix() {
  if (m_tool) m_tool->updateMatrix();
}
