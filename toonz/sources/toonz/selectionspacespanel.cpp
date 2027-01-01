#include "floatingpanelcommand.h"
#include "menubarcommandids.h"
#include "pane.h"
#include "tools/rasterselection.h"
#include "toonzqt/uitranslations.h"

namespace {
class SelectionSpacesFactory final : public TPanelFactory {
public:
  SelectionSpacesFactory() : TPanelFactory("SelectionSpaces") {}
  void initialize(TPanel *panel) override {
    panel->setWidget(RasterSelection::createSpaceBrowser(panel));
    UiTranslations::setCaption(panel, "windowTitle",
                               QObject::tr("Selection Spaces"));
  }
} selectionSpacesFactory;

OpenFloatingPanel openSelectionSpaces(MI_OpenSelectionSpaces, "SelectionSpaces",
                                      QObject::tr("Selection Spaces"));
}  // namespace
