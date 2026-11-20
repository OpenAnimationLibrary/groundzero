#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>

class TColorStyle;

namespace GroundzeroAutomation {

// Document palette tools that bring studio palettes in and manage the native
// studio-palette links of level styles (library-palettes slice 2):
// palette.links, palette.studio.load, palette.link.set, palette.link.update
// and palette.reference_colors.apply.
QJsonArray paletteLinkOperations();
QJsonValue executePaletteLinks(Context& context, const QString& method,
                               const QJsonObject& params);

// Check one style's link names against the persistence profile: a global name
// `[+-]<palette id>-<index>` or none, an original name of 1-128 characters not
// starting with @ only beside a global name, and the edited flag only beside
// an original name.
//
// Throws:
//   Error: unsupported_style when the names cannot round-trip natively.
void validateStyleLinkProfile(const TColorStyle& style);

// Add a linked style's global name, original name and edited flag to its
// package manifest entry. Styles without a global name are left unchanged,
// so manifests of earlier packages stay equal.
QJsonObject withStyleLinkManifest(const TColorStyle& style, QJsonObject entry);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationPaletteLinksTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
