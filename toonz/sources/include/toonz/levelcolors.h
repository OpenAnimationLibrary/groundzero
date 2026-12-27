#pragma once

#include <QColor>

#include "toonz/preferences.h"
#include "toonz/txshleveltypes.h"

namespace LevelColors {
struct Entry {
  int type;
  PreferencesItemId id;
  const char *key;
  const char *label;
  int hue, saturation, lightness;

  QColor initial() const {
    return QColor::fromRgb(
        QColor::fromHslF(hue / 360., saturation / 100., lightness / 100.)
            .rgb());
  }
  bool hasThemeColor() const {
    return type != TZI_XSHLEVEL && type != SVG_XSHLEVEL &&
           !isNativeModelLevel(type);
  }
};

// HSL percentages follow the OpenToonz Default stylesheet.
inline constexpr Entry entries[] = {
    {PLI_XSHLEVEL, levelColorVector, "Vector",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Toonz Vector"), 60, 25, 42},
    {TZP_XSHLEVEL, levelColorToonzRaster, "ToonzRaster",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Toonz Raster"), 134, 25, 36},
    {OVL_XSHLEVEL, levelColorRaster, "Raster",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Raster"), 206, 25, 45},
    {SVG_XSHLEVEL, levelColorSvg, "Svg",
     QT_TRANSLATE_NOOP("PreferencesPopup", "SVG"), 184, 63, 35},
    {AM_XSHLEVEL, levelColorAm, "Am",
     QT_TRANSLATE_NOOP("PreferencesPopup", "A:M Model"), 268, 50, 38},
    {GLB_XSHLEVEL, levelColorGlb, "Glb",
     QT_TRANSLATE_NOOP("PreferencesPopup", "GLB Model"), 343, 49, 45},
    {TZI_XSHLEVEL, levelColorScan, "Scan",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Scan"), 42, 70, 52},
    {CHILD_XSHLEVEL, levelColorChild, "Child",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Sub-Xsheet"), 285, 20, 39},
    {MESH_XSHLEVEL, levelColorMesh, "Mesh",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Mesh"), 246, 22, 44},
    {PLT_XSHLEVEL, levelColorPalette, "Palette",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Palette"), 170, 27, 41},
    {META_XSHLEVEL, levelColorMeta, "Meta",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Meta"), 170, 27, 41},
    {ZERARYFX_XSHLEVEL, levelColorFx, "Fx",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Zerary FX"), 32, 23, 37},
    {SND_XSHLEVEL, levelColorSound, "Sound",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Sound"), 170, 27, 41},
    {SND_TXT_XSHLEVEL, levelColorNote, "Note",
     QT_TRANSLATE_NOOP("PreferencesPopup", "Note"), 0, 0, 62},
};

inline QColor background(int type) {
  for (const auto &entry : entries) {
    if (entry.type != type) continue;
    auto *prefs = Preferences::instance();
    if (entry.hasThemeColor() &&
        prefs->getItem(useThemeLevelColors).value.toBool())
      break;
    return prefs->getItem(entry.id).value.value<QColor>();
  }
  return {};
}

inline QColor selected(const QColor &base) {
  if (base == QColor(158, 158, 158)) return QColor(196, 196, 196);
  const double light = base.lightnessF();
  const double delta = light > 0.75 ? -0.16 : 0.12;
  return QColor::fromHslF(
      base.hslHueF(),
      qMin(1., double(base.hslSaturationF()) + (base.hslHue() < 0 ? 0. : 0.08)),
      light + delta);
}

inline QColor border(const QColor &base) {
  if (base == QColor(158, 158, 158)) return QColor(102, 102, 102);
  const double light = base.lightnessF();
  return QColor::fromHslF(base.hslHueF(), base.hslSaturationF(),
                          light < .15 ? light + .2 : light - .15);
}

inline QColor text(const QColor &base) {
  return qGray(base.rgb()) >= 145 ? Qt::black : Qt::white;
}
}  // namespace LevelColors
