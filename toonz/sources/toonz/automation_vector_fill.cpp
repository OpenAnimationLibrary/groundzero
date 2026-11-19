#include "automation_drawing_common.h"

#include "tgeometry.h"
#include "tvectorimage.h"
#include "toonz/txshsimplelevel.h"

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

QJsonObject fillVector(Context& context, Document& document,
                       const QJsonObject& params) {
  sharing(params);
  if (requiredString(params, "coordinate_space") != "drawing_native")
    invalid("Vector fill uses drawing_native coordinates");
  auto* level         = simpleLevel(document, params);
  const auto frame    = frameId(params);
  const auto original = vectorFor(level, frame);
  const TPointD point(number(params, "x", -kMaxCoordinate, kMaxCoordinate),
                      number(params, "y", -kMaxCoordinate, kMaxCoordinate));
  const int style = styleId(params, paletteFor(level));
  TVectorImageP vector(original->cloneImage());
  vector->findRegions();
  const int previous = vector->fill(point, style);
  if (previous == style)
    return {{"previous_style_id", previous},
            {"style_id", style},
            {"sharing", "all_exposures"},
            {"changed", false}};
  if (previous < 0)
    throw Error("not_found", "No closed vector region contains the fill point");
  publish(context, level, frame, vector);
  return {{"previous_style_id", previous},
          {"style_id", style},
          {"sharing", "all_exposures"}};
}

}  // namespace

void vectorFillCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("coordinate_space", choice({"drawing_native"}));
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("x", QJsonObject{{"type", "number"},
                                     {"minimum", -kMaxCoordinate},
                                     {"maximum", kMaxCoordinate}});
  properties.insert("y", properties.value("x"));
  properties.insert("style_id", range(0, kMaxStyles - 1));
  tools.append(
      operation("vector.fill",
                "Assign a style to the native closed region containing a point",
                properties,
                {"document_id", "level_id", "drawing_id", "coordinate_space",
                 "sharing", "x", "y", "style_id"},
                true));
}

void addVectorFillHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"vector.fill", fillVector}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
