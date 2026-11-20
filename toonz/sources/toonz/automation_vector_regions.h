#pragma once

#include "automation.h"
#include "tvectorimage.h"

class TFrameId;
class TPalette;

namespace GroundzeroAutomation {

/// The vector base shared by every vector writer (w5-vector slice V0): the
/// canonical publication step.
namespace VectorBase {

/// A vector drawing as the native PLI writer and reader give it back, which
/// is what a saved package reopens to.
struct CanonicalVector final {
  TVectorImageP image;
  /// Native round trips run until one changed nothing.
  int roundTrips = 0;
};

/// Encode `candidate` with the level writer the package save uses and decode
/// it with the level reader its reopen uses, in a private scratch folder,
/// until the encoding of the decoded drawing equals the encoding it came
/// from (D-VW-4). Stroke ids, the palette and the stacking order of the
/// candidate are kept; nothing of the candidate is changed.
///
/// Throws:
///   Error: native_error with details.reason canonical_round_trip when the
///   native writer or reader fails, changes the stroke count, or no fixed
///   point is reached within the bounded number of round trips.
CanonicalVector canonicalVector(const Context& context,
                                const TVectorImageP& candidate,
                                TPalette* palette, const TFrameId& frame);

}  // namespace VectorBase

}  // namespace GroundzeroAutomation
