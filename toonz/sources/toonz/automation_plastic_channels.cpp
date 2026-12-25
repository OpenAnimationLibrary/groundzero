#include "automation.h"
#include "automation_animation.h"
#include "automation_plastic.h"

#include "ext/plasticdeformerstorage.h"
#include "ext/plasticskeletondeformation.h"
#include "tdoublekeyframe.h"
#include "toonz/stage.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"

#include <cmath>
#include <set>

namespace GroundzeroAutomation {
namespace {

using SkDP = PlasticSkeletonDeformationP;

// The PA-8 mesh API exposes these three channels even when the native
// deformation also holds spatial controls for an A:M rig.
struct VertexChannel {
  SkVD::Params param;
  const char* name;
  const char* unit;
};
constexpr VertexChannel VertexChannels[] = {
    {SkVD::ANGLE, "vertex_angle", "degree"},
    {SkVD::DISTANCE, "vertex_distance", "inch"},
    {SkVD::SO, "vertex_so", "scalar"}};
constexpr int VertexChannelCount = sizeof VertexChannels / sizeof *VertexChannels;

[[noreturn]] void refuse(const QString& code, const QString& reason,
                         const QString& message, QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error(code, message, details);
}

QString columnHandle(const QJsonObject& params) {
  const QJsonValue value = params.value("column_id");
  if (!value.isString() || value.toString().isEmpty())
    throw Error("invalid_params", "column_id must be a non-empty string.");
  return value.toString();
}

TStageObject* meshObject(Document& document, TXshColumn* column) {
  TXsheet* sheet = document.scene->getXsheet();
  if (column->getXsheet() != sheet || column->getIndex() < 0)
    refuse("unsupported_target", "not_in_sheet",
           "The column is not in the document's current sheet.");
  return sheet->getStageObject(TStageObjectId::ColumnId(column->getIndex()));
}

void addVertex(const AutomationPlasticCurve& base, const QString& name,
               SkVD& deformation, std::vector<AutomationPlasticCurve>& curves) {
  for (const auto& channel : VertexChannels) {
    AutomationPlasticCurve curve = base;
    curve.curve                  = deformation.m_params[channel.param].getPointer();
    curve.channel                = channel.name;
    curve.unit                   = channel.unit;
    curve.vertex                 = name;
    curve.inches                 = channel.param == SkVD::DISTANCE;
    curves.push_back(curve);
  }
}

bool isConvertible(const TDoubleKeyframe& key) {
  return key.m_type != TDoubleKeyframe::Expression &&
         key.m_type != TDoubleKeyframe::SimilarShape &&
         key.m_type != TDoubleKeyframe::File;
}

TDoubleKeyframe inInches(TDoubleKeyframe key) {
  key.m_value      = automationPlasticInches(key.m_value);
  key.m_speedIn.y  = automationPlasticInches(key.m_speedIn.y);
  key.m_speedOut.y = automationPlasticInches(key.m_speedOut.y);
  return key;
}

TDoubleKeyframe inNative(TDoubleKeyframe key) {
  key.m_value      = automationStoredDouble(key.m_value * Stage::inch);
  key.m_speedIn.y  = automationStoredDouble(key.m_speedIn.y * Stage::inch);
  key.m_speedOut.y = automationStoredDouble(key.m_speedOut.y * Stage::inch);
  return key;
}

std::set<int> attachedIds(const SkDP& deformation) {
  std::set<int> ids;
  PlasticSkeletonDeformation::skelId_iterator id, end;
  deformation->skeletonIds(id, end);
  for (; id != end; ++id) ids.insert(*id);
  return ids;
}

void requireAttached(const std::set<int>& ids, double value, double frame) {
  if (value != std::floor(value) || !ids.count(int(value)))
    throw Error("invalid_argument",
                "plastic_skeleton_id values name attached skeletons.",
                {{"reason", "skeleton_id_value"},
                 {"frame", frame},
                 {"value", value}});
}

}  // namespace

bool automationIsMeshColumn(Document& document, const QJsonObject& params) {
  TXshColumn* column = document.column(columnHandle(params));
  return column && column->getMeshColumn();
}

std::vector<AutomationPlasticCurve> automationPlasticCurves(
    Document& document, const QJsonObject& params, int maxChannels) {
  TXshColumn* column = document.column(columnHandle(params));
  AutomationPlasticCurve base;
  base.object            = meshObject(document, column);
  const SkDP deformation = base.object->getPlasticSkeletonDeformation();
  if (!deformation)
    refuse("unsupported_target", "no_deformation",
           "The mesh column has no Plastic deformation; make one with "
           "plastic.skeleton.create.");
  std::vector<AutomationPlasticCurve> curves;
  if (params.contains("plastic_vertex")) {
    const QString name = params.value("plastic_vertex").toString();
    SkVD* vertex       = deformation->vertexDeformation(name);
    if (!vertex)
      throw Error("unsupported_channel",
                  "The mesh column has no Plastic vertex of that name.",
                  {{"plastic_vertex", name}});
    addVertex(base, name, *vertex, curves);
    return curves;
  }
  AutomationPlasticCurve ids = base;
  ids.curve                  = deformation->skeletonIdsParam().getPointer();
  ids.channel                = "plastic_skeleton_id";
  ids.unit                   = "scalar";
  curves.push_back(ids);
  PlasticSkeletonDeformation::vd_iterator it, end;
  deformation->vertexDeformations(it, end);
  for (; it != end; ++it) {
    if (int(curves.size()) + VertexChannelCount > maxChannels)
      throw Error("resource_limit",
                  "The rig has too many vertex channels to list; name one "
                  "vertex with plastic_vertex.");
    addVertex(base, *(*it).first, *(*it).second, curves);
  }
  return curves;
}

TDoubleParamP automationPlasticShown(const AutomationPlasticCurve& curve) {
  TDoubleParamP shown(new TDoubleParam(*curve.curve));
  if (!curve.inches) return shown;
  for (int index = 0; index < shown->getKeyframeCount(); ++index) {
    const TDoubleKeyframe key = shown->getKeyframe(index);
    if (!isConvertible(key))
      throw Error("unsupported_interpolation",
                  "A vertex_distance curve with expression, similar-shape or "
                  "file keys has no inch values.",
                  {{"frame", key.m_frame}});
    shown->setKeyframe(index, inInches(key));
  }
  shown->setDefaultValue(automationPlasticInches(shown->getDefaultValue()));
  return shown;
}

void automationRequirePlasticEdit(const AutomationPlasticCurve& curve,
                                  const TDoubleParam& shown,
                                  const AnimationKeyEdit& edit) {
  if (curve.channel != "plastic_skeleton_id") return;
  TDoubleParamP prospective(new TDoubleParam(shown));
  applyAnimationKeyEdit(*prospective, edit);
  const std::set<int> ids =
      attachedIds(curve.object->getPlasticSkeletonDeformation());
  if (prospective->getKeyframeCount() == 0)
    requireAttached(ids, prospective->getDefaultValue(), 0);
  for (int index = 0; index < prospective->getKeyframeCount(); ++index) {
    const TDoubleKeyframe key = prospective->getKeyframe(index);
    if (key.m_type != TDoubleKeyframe::Constant || key.m_step != 1)
      throw Error("invalid_argument",
                  "plastic_skeleton_id keys are constant with step 1.",
                  {{"reason", "constant_keys"}, {"frame", key.m_frame}});
    requireAttached(ids, key.m_value, key.m_frame);
  }
}

void automationApplyPlasticEdit(const AutomationPlasticCurve& curve,
                                const AnimationKeyEdit& edit) {
  AnimationKeyEdit native = edit;
  if (curve.inches)
    for (TDoubleKeyframe& key : native.keys) key = inNative(key);
  applyAnimationKeyEdit(*curve.curve, native);
  PlasticDeformerStorage::instance()->invalidateDeformation(
      curve.object->getPlasticSkeletonDeformation().getPointer());
}

}  // namespace GroundzeroAutomation
