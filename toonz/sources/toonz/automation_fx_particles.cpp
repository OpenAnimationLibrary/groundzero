#include "automation_fx_particles.h"
#include "automation.h"
#include "automation_fx_profile.h"

#include "tconst.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "trasterfx.h"
#include "toonz/dpiscale.h"
#include "toonz/tcolumnfx.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace GroundzeroAutomation {
namespace {

// The native bounding box is enlarged by 3 on every side before a sprite is
// sized (stdfx/particlesengine.cpp:920).
constexpr double kSpriteMargin = 3;

int integerValue(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TIntParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error",
                "A particle effect lacks an integer parameter.",
                {{"parameter", name}});
  return param->getValue();
}

TRangeParam* rangeParam(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TRangeParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "A particle effect lacks a range parameter.",
                {{"parameter", name}});
  return param;
}

// The widest side, in fx units, of the box any drawing the column exposes
// fills at the identity affine, once its dpi is made up for; 0 when a box
// cannot be measured here or is unbounded (the native then sizes the sprite
// from the output tile).
double widestDrawing(TLevelColumnFx* column, int first, int last) {
  TRenderSettings settings;
  std::set<std::pair<TXshLevel*, TFrameId>> seen;
  TXshLevelColumn* cells = column->getColumn();
  double widest          = 0;
  for (int row = first; row <= last; ++row) {
    const TXshCell& cell = cells->getCell(row);
    if (cell.isEmpty()) continue;
    if (!seen.insert({cell.m_level.getPointer(), cell.m_frameId}).second)
      continue;
    TRectD box;
    try {
      column->getBBox(row, box, settings);
    } catch (...) {
      return 0;
    }
    if (box.isEmpty()) continue;
    if (box == TConsts::infiniteRectD) return 0;
    box    = automationDpiPlacedBox(column, row, box);
    widest = std::max({widest, box.getLx(), box.getLy()});
  }
  return widest;
}

}  // namespace

TRectD automationDpiPlacedBox(TLevelColumnFx* column, int row,
                              const TRectD& box) {
  const TXshCell& cell = column->getColumn()->getCell(row);
  TXshSimpleLevel* simple = cell.getSimpleLevel();
  return simple ? getDpiAffine(simple, cell.m_frameId, true) * box : box;
}

double automationParticleCurveExtreme(TDoubleParam* curve, bool maximum) {
  double extreme = curve->getDefaultValue();
  if (!curve->hasKeyframes()) return extreme;
  bool first         = true;
  const int count    = curve->getKeyframeCount();
  const auto include = [&](double value) {
    extreme = first ? value : (maximum ? std::max(extreme, value)
                                       : std::min(extreme, value));
    first   = false;
  };
  for (int index = 0; index < count; ++index) {
    const TDoubleKeyframe& key = curve->getKeyframe(index);
    include(key.m_value);
    if (key.m_type == TDoubleKeyframe::SpeedInOut && index + 1 < count)
      include(key.m_value + key.m_speedOut.y);
    if (key.m_prevType == TDoubleKeyframe::SpeedInOut)
      include(key.m_value + key.m_speedIn.y);
  }
  return extreme;
}

double automationParticleMaximumScale(TFx* effect) {
  return automationParticleCurveExtreme(
      rangeParam(effect, "scale")->getMax().getPointer(), true);
}

AutomationParticleArtwork automationParticleArtwork(TFx* effect) {
  AutomationParticleArtwork result;
  const auto refuse = [&result](const char* reason, const char* cause) {
    result.reason = reason;
    result.cause  = cause;
    return result;
  };
  TFxPort* port = effect->getInputPort("Texture1");
  TFx* input    = port ? port->getFx() : nullptr;
  if (!input) return refuse("missing_input", "unconnected");
  if (dynamic_cast<TZeraryColumnFx*>(input))
    return refuse("artwork_unbounded", "generator");
  auto* column = dynamic_cast<TLevelColumnFx*>(input);
  if (!column || !column->getColumn())
    return refuse("missing_input", "not_a_column");
  TXshLevelColumn* cells = column->getColumn();
  if (!cells->isPreviewVisible()) return refuse("missing_input", "hidden");
  int first = 0, last = -1;
  if (cells->getRange(first, last) <= 0 || last < first)
    return refuse("missing_input", "empty");
  result.column   = column;
  result.firstRow = first;
  result.rowCount = last - first + 1;
  if (result.rowCount > kParticleMaximumArtworkRows)
    return refuse("artwork_unbounded", "too_many_rows");
  return result;
}

int automationParticleTicks(TFx* effect, int frame) {
  const int step  = std::max(1, integerValue(effect, "step"));
  const int start = integerValue(effect, "starting_frame");
  const int tick  = int(std::floor(double(frame) / step));
  return std::max(0, tick - (start - 1));
}

double automationParticleWidestDrawing(
    const AutomationParticleArtwork& artwork) {
  if (!artwork.column) return 0;
  return widestDrawing(artwork.column, artwork.firstRow,
                       artwork.firstRow + artwork.rowCount - 1);
}

int automationParticleSpritePixels(TFx* effect, double widest,
                                   double pixelsPerUnit) {
  if (widest <= 0 || !std::isfinite(pixelsPerUnit)) return 0;
  const double scale = automationParticleMaximumScale(effect) / 100;
  const double side  = widest + 2 * kSpriteMargin;
  return int(std::ceil(side * pixelsPerUnit * scale));
}

QJsonObject automationParticleBlock(TFx* effect, const QString& fxId,
                                    const AutomationParticleArtwork& artwork,
                                    int width, int height, int firstFrame,
                                    int lastFrame, double minimumDeterminant,
                                    double maximumDeterminant) {
  const bool random = automationFxParticleReplay(effect).randomAccess;
  QJsonObject block{
      {"fx_id", fxId},
      {"random_seed", integerValue(effect, "random_seed")},
      {"starting_frame", integerValue(effect, "starting_frame")},
      {"step", integerValue(effect, "step")},
      {"replay_mode", random ? "random_access" : "sequential"},
      {"history", "cold"},
      {"history_start", firstFrame},
      {"simulated_ticks", automationParticleTicks(effect, lastFrame)},
      {"camera", QJsonObject{{"width", width}, {"height", height}}},
      {"determinant_range",
       QJsonArray{minimumDeterminant, maximumDeterminant}}};
  if (artwork.column)
    block.insert("artwork", QJsonObject{{"column_id", artwork.columnId},
                                        {"first_row", artwork.firstRow},
                                        {"row_count", artwork.rowCount}});
  return block;
}

QJsonArray automationParticleResults(QJsonArray& rows, bool preview) {
  QJsonArray results;
  for (int index = 0; index < rows.size(); ++index) {
    QJsonObject row = rows.at(index).toObject();
    if (!row.contains("particles")) continue;
    // Not take(): Qt 5.15.2's QJsonObject::take moves the value out before it
    // detaches, so it empties the block in every copy sharing the row (the
    // job's provenance), and the next record would show an empty block.
    QJsonObject block = row.value("particles").toObject();
    row.remove("particles");
    if (!preview && block.value("replay_mode").toString() == "sequential")
      block.insert("history", "warm_from_job_start");
    results.append(block);
    rows.replace(index, row);
  }
  return results;
}

}  // namespace GroundzeroAutomation
