#include "automation_fx_profile_types.h"

// The compositing modes family (w8-fx-families S9a): the 22 ino blend modes
// and the seven core combinations. It does not gate the W8 exit (D-FF-9).
// None is live (rule 16 of the W7 file map).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

// The ino blends share TBlendForeBackRasterFx (stdfx/ino_common.cpp): per
// pixel, in float, native version 2 (colour space by gamma adjust), no
// randomness and no thread. The linear colour space takes powers of the colour
// space gamma, hence libm. With Back open the native blends Fore onto an
// uncleared tile, so Back is a required input and a render with it open is
// refused. Opacity keeps its native range (0 to 1, Add 0 to 10) and gamma
// adjust -5 to 5.
Row blend(Row row) {
  return row.requiredInput("Back").preflightCheck("blend_back_input");
}

// The seven core combinations follow the ino blends: the Source group of six
// composites in port order (common/tfx/binaryFx.cpp) like over, multiply,
// screen and blend, and atop has an Up and a Down. Add's value has no native
// range: tround(up * value) overflows (toperators.cpp).
std::vector<Row> rows() {
  return {
      blend(Row("STD_inoAddFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoColorBurnFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoColorDodgeFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoCrossDissolveFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoDarkenFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoDarkerColorFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoDivideFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoHardLightFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoHardMixFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoLightenFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoLighterColorFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoLinearBurnFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoLinearDodgeFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoLinearLightFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoMultiplyFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoOverFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoOverlayFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoPinLightFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoScreenFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoSoftLightFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoSubtractFx", 2, Float::Float, Platform::Libm)),
      blend(Row("STD_inoVividLightFx", 2, Float::Float, Platform::Libm)),
      Row("addFx", 1, Float::Float, Platform::Arith)
          .bound("value", 0, 100),
      Row("atopFx", 1, Float::Float, Platform::Arith),
      Row("colorBurnFx", 1, Float::Float, Platform::Arith),
      Row("colorDodgeFx", 1, Float::Float, Platform::Arith),
      Row("maxFx", 1, Float::Float, Platform::Arith),
      Row("minFx", 1, Float::Float, Platform::Arith),
      Row("subFx", 1, Float::Float, Platform::Arith)};
}

}  // namespace

const AutomationFxFamily& automationFxFamilyCompositing() {
  static const AutomationFxFamily family{"compositing", rows(), {}, {}, {}, {}};
  return family;
}

}  // namespace GroundzeroAutomation
