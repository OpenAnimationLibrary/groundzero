#include "automation.h"
#include "automation_fx_kinds_titles.h"
#include "automation_fx_profile_types.h"

// The titles family (w8-fx-families S4): titles, gradients, levels and
// palette-aware effects, and the parameter kinds they and the particles
// family use (automation_fx_kinds_titles.cpp).

namespace GroundzeroAutomation {

const AutomationFxFamily& automationFxFamilyTitles() {
  static const AutomationFxFamily family{
      "titles", {}, {}, {}, automationFxTitleKinds(), {}};
  return family;
}

}  // namespace GroundzeroAutomation
