#include "automation_vector_regions.h"
#include "automation_drawing_digest.h"

#include "tstroke.h"

namespace GroundzeroAutomation {
namespace VectorBase {

CanonicalVector canonicalVector(const Context& context,
                                const TVectorImageP& candidate,
                                TPalette* palette, const TFrameId& frame) {
  const CanonicalDrawing canonical = canonicalDrawing(
      context, TImageP(candidate.getPointer()), palette, frame);
  const TVectorImageP image = canonical.image;
  // The decoded strokes stand where the candidate's stood, so they take the
  // candidate's native ids, as cloneImage gives a clone its source's ids.
  if (!image || image->getStrokeCount() != candidate->getStrokeCount())
    throw Error("native_error",
                "The native PLI reader changed the stroke count; nothing "
                "changed.",
                {{"reason", "canonical_round_trip"}});
  for (UINT index = 0; index < candidate->getStrokeCount(); ++index)
    image->getStroke(index)->setId(candidate->getStroke(index)->getId());
  return {image, canonical.roundTrips};
}

}  // namespace VectorBase
}  // namespace GroundzeroAutomation
