#include "automation_cleanup.h"
#include "automation_conversion.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/cleanupcolorstyles.h"
#include "toonz/cleanupparameters.h"
#include "toonz/tcleanupper.h"

#include <QJsonArray>
#include <QJsonObject>

#include <iostream>
#include <stdexcept>
#include <string>
#include <typeinfo>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("cleanup: " + message);
}

QJsonObject settings() {
  return {
      {"line_processing", "greyscale"},
      {"camera",
       QJsonObject{{"width_px", 640}, {"height_px", 480}, {"width_inch", 6.4}}},
      {"rotate", 0},
      {"flip_x", false},
      {"flip_y", false},
      {"offset_x", 0},
      {"offset_y", 0},
      {"autocenter", QJsonObject{{"type", "none"}}},
      {"sharpness", 90},
      {"despeckling", 2},
      {"antialias", "standard"},
      {"black", QJsonObject{{"brightness", 0},
                            {"contrast", 50},
                            {"color_threshold", 70},
                            {"white_threshold", 10}}},
      {"colors", QJsonArray()},
      {"on_empty_drawing", "keep"}};
}

// The field a refusal names, or "accepted".
QString refusal(const QJsonObject& candidate) {
  try {
    requireCleanupSettings(candidate);
  } catch (const Error& error) {
    return error.code == "invalid_params"
               ? error.details.value("field").toString()
               : error.code;
  }
  return "accepted";
}

void expect(const QJsonObject& candidate, const QString& field,
            const std::string& what) {
  const QString actual = refusal(candidate);
  require(actual == field, what + ": expected " + field.toStdString() +
                               ", got " + actual.toStdString());
}

// Line processing, colours, antialias, autocenter and camera: every
// combination the schema admits but the native cleanup cannot honour.
void settingsMatrix() {
  expect(settings(), "accepted", "greyscale with black");
  QJsonObject none = settings();
  none.insert("line_processing", "none");
  expect(none, "settings.black", "black without line processing");
  none.remove("black");
  expect(none, "accepted", "no line processing without black");
  QJsonObject grey = settings();
  grey.insert("colors", QJsonArray{QJsonObject{{"color", QJsonArray{255, 0, 0}},
                                               {"brightness", 0},
                                               {"contrast", 50},
                                               {"hue_range", 60},
                                               {"line_width", 50}}});
  expect(grey, "settings.colors", "colours with greyscale processing");
  grey.insert("line_processing", "color");
  expect(grey, "accepted", "colours with colour processing");
  QJsonObject morph = settings();
  morph.insert("antialias", "morphological");
  expect(morph, "settings.morphological_intensity",
         "morphological antialias without an intensity");
  morph.insert("morphological_intensity", 70);
  expect(morph, "accepted", "morphological antialias with an intensity");
  QJsonObject intensity = settings();
  intensity.insert("morphological_intensity", 70);
  expect(intensity, "settings.morphological_intensity",
         "an intensity without morphological antialias");
  QJsonObject guided = settings();
  guided.insert("autocenter", QJsonObject{{"type", "field_guide"},
                                          {"field_guide", "fld_12_acme"},
                                          {"peg_side", "bottom"}});
  expect(guided, "settings.autocenter.on_failure",
         "a field guide without a failure policy");
  QJsonObject dense = settings();
  dense.insert(
      "camera",
      QJsonObject{{"width_px", 8000}, {"height_px", 10}, {"width_inch", 1}});
  expect(dense, "settings.camera", "an output DPI of 8000");
  dense.insert(
      "camera",
      QJsonObject{{"width_px", 8192}, {"height_px", 8192}, {"width_inch", 10}});
  expect(dense, "resource_limit", "a camera past 16,777,216 pixels");
  require(cleanupOutputFormat(none) == "rgba8" &&
              cleanupOutputFormat(settings()) == "toonzRaster",
          "the output format does not follow line processing");
}

// The nine shipped guides are embedded with the digests they are pinned to.
void guidesArePinned() {
  const QJsonArray guides = fieldGuideCatalog();
  require(guides.size() == 9, "not every shipped field guide is embedded");
  for (const QJsonValue& value : guides) {
    const QJsonObject guide = value.toObject();
    require(guide.value("holes").toInt() == 3,
            "a shipped guide does not list 3 holes");
    require(guide.value("sha256").toString().size() == 64,
            "a guide carries no digest");
  }
}

// P-10: the Toonz palette of a cleanup palette holds plain solid styles,
// which the document profile admits.
void cleanupPaletteIsSolid() {
  static CleanupParameters parameters;
  TPalette* cleanup = parameters.m_cleanupPalette.getPointer();
  cleanup->getPage(0)->addStyle(
      cleanup->addStyle(new TColorCleanupStyle(TPixel32::Red)));
  TCleanupper::instance()->setParameters(&parameters);
  TPaletteP toonz =
      TCleanupper::instance()->createToonzPaletteFromCleanupPalette();
  require(toonz->getStyleCount() >= 3, "the Toonz palette lost a colour");
  for (int id = 1; id < toonz->getStyleCount(); ++id) {
    const TColorStyle& style = *toonz->getStyle(id);
    require(typeid(style) == typeid(TSolidColorStyle),
            "a cleanup style became a non-solid style");
  }
  std::cout << "probe P-10: the cleanup palette's Toonz palette has "
            << toonz->getStyleCount() << " solid styles\n";
}

}  // namespace

void runAutomationCleanupTests(Context&) {
  settingsMatrix();
  guidesArePinned();
  cleanupPaletteIsSolid();
  std::cout << "automation-cleanup-test: settings, guides and palette PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
