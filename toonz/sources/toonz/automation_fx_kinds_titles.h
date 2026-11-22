#pragma once

// The parameter kinds of the titles family (w8-fx-families S4, slice T0):
// range, spectrum and font take every parameter of their native type
// (particles takes range and spectrum this way); text and style_index_list
// take only the string parameters a row names.

#include <vector>

namespace GroundzeroAutomation {

struct AutomationFxParameterKind;

const std::vector<const AutomationFxParameterKind*>& automationFxTitleKinds();

}  // namespace GroundzeroAutomation
