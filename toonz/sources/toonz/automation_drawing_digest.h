#pragma once

#include "automation.h"
#include "timage.h"
#include "traster.h"

class TFrameId;
class TMetaObject;
class TPalette;
class TVectorImage;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

/// A drawing as the native level writer and reader of its format give it back,
/// which is what a saved package reopens to.
struct CanonicalDrawing final {
  TImageP image;
  /// Native round trips run until one changed nothing.
  int roundTrips = 0;
};

/// Encode `candidate` with the level writer the package save uses for its
/// format and decode it with the level reader its reopen uses, in a private
/// scratch folder, until the encoding of the decoded drawing equals the
/// encoding it came from (w5-vector D-VW-4). The decoded drawing gets
/// `palette`, as the reopen restores it; nothing of the candidate is changed.
///
/// Vector and META drawings need it: the PNG and TLV writers store every
/// pixel of a raster drawing exactly (AM-VW-1-7), so raster drawings are
/// published as they are. A META drawing (.tzm) keeps numbers with 12
/// significant digits, so it is a fixed point after one trip; it has no
/// palette, and `palette` is then null (only a vector drawing requires one).
///
/// Throws:
///   Error: native_error with details.reason canonical_round_trip when the
///   native writer or reader fails, a vector drawing comes without a palette,
///   or no fixed point is reached within the bounded number of round trips;
///   unsupported_type for another image.
CanonicalDrawing canonicalDrawing(const Context& context,
                                  const TImageP& candidate, TPalette* palette,
                                  const TFrameId& frame);

/// Limit each colour channel of a premultiplied RGBA8 raster to its pixel's
/// alpha: the pixels an 8-bit straight-alpha PNG stores and reopens. Only a
/// conversion that can produce a colour above its alpha (float to 8-bit)
/// needs it; every other producer already gives such pixels.
void limitColoursToAlpha(const TRaster32P& raster);

/// The canonical drawing digest v1 (w5-styles-raster slice C0, defined by
/// drawing-tools and extended by w5-vector AM-VW-2): "sha256:" and the
/// SHA-256 of the compact, key-sorted JSON record of one drawing.
///
/// - Vector: `gap_tolerance_centi`; strokes in stacking order, each with its
///   control points (x, y, radius printed with 17 significant digits), style,
///   closed flag, opacity scalar and knots, outline options and group path
///   (the first stroke index of each enclosing group, outermost first); and
///   regions depth first from the top-level regions through their
///   subregions, each with its style, depth and sorted boundary stroke
///   indices (-1 for an autoclose edge), computed on a clone.
/// - RGBA8 and Toonz raster: format, width, height, savebox and the SHA-256
///   of the pixels, rows bottom to top (RGBA8 as R, G, B, A bytes; Toonz
///   raster as ink and paint big-endian 16-bit and tone 8-bit). Toonz raster
///   adds its DPI, which TLV stores per drawing; an RGBA8 drawing's DPI is
///   its level's setting (PNG keeps only whole pixels per metre), compared
///   at reopen with the level settings (AM-VW-1-8).
///
/// - META: format "meta" and the objects in their list order, each as
///   metaObjectRecord gives it.
///
/// Throws:
///   Error: unsupported_type for any other image.
QString drawingContentDigest(const TImageP& image);

/// The canonical record of one META object (w5-styles-raster D-SR-22):
/// {type, data}, where data is the object's TVariant with map keys sorted,
/// numbers as "n:" and 17 significant digits, strings as "s:" and the text,
/// booleans, nulls and lists in order. It does not depend on the interning
/// order that orders a .tzm file's keys.
QJsonObject metaObjectRecord(const TMetaObject& object);

/// The digest of the strokes [first, first + count) of a vector drawing in
/// the same canonical form, without regions or gap tolerance. Group paths
/// keep only the groups nested deeper than `outerDepth`, as indices relative
/// to `first`, so an unchanged group span keeps its digest wherever it
/// stands.
QString vectorStrokesDigest(const TVectorImage& image, int first, int count,
                            int outerDepth);

/// The drawing's native autoclose tolerance in hundredths, the unit PLI
/// keeps (tiio_pli.cpp, the tolerance tag).
int gapToleranceCenti(const TVectorImage& image);

/// Check a reopened level against its package manifest entry: each drawing's
/// recorded `content_digest` must equal the reopened drawing's. A package
/// written before content digests (C0) records none; its vector level is
/// checked by the `stroke_opacity_sha256` it recorded instead, so packages
/// saved by older builds still open.
///
/// Throws:
///   Error: invalid_package with details {section: drawings, level} and the
///   drawing when one differs.
void requireReopenedDrawings(TXshSimpleLevel& level, const QJsonObject& entry);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationDrawingDigestTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
