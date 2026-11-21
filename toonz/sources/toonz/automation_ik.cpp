#include "automation_ik.h"
#include "automation.h"
#include "automation_animation.h"
#include "automation_consequences.h"
#include "automation_rig.h"
#include "automation_rig_bake.h"

#include "tdoubleparam.h"
#include "toonz/ikengine.h"
#include "toonz/skeleton.h"
#include "toonz/stageunits.h"
#include "toonz/toonzscene.h"
#include "toonz/tpinnedrangeset.h"
#include "toonz/tstageobject.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"

#include <cmath>
#include <map>
#include <set>

// rig.ik.apply (contract w6-rigs RA-9): the IK sub-tool of the Skeleton
// tool (tnztools/skeletonsubtools.cpp, IKTool) re-implemented without its
// TTool state. The active chain is built as initEngine builds it, solved by
// the toonzlib IKEngine (250 damped least squares steps per drag, as one
// mouse move), and written as IKTool::apply writes it, including the foot
// correction on the first frame of a pin.
namespace GroundzeroAutomation {
namespace {

constexpr double ConvergedInch = 1e-3;
constexpr double Radians       = M_PI / 180.0;

using Bone = Skeleton::Bone;

// skeletonsubtools.cpp's Graph: the active chain's links and leaf types.
class ChainGraph final {
public:
  using Links = std::set<int>;
  enum LeafType { Pinned = 0x1, Temp = 0x2, ChildEnd = 0x4, ParentEnd = 0x8 };

  int touch(int id) {
    m_nodes[id];
    return id;
  }
  bool isNode(int id) const { return m_nodes.count(id) > 0; }
  void link(int a, int b) {
    m_nodes[a].insert(b);
    m_nodes[b].insert(a);
  }
  const Links& links(int id) const {
    static const Links empty;
    const auto found = m_nodes.find(id);
    return found == m_nodes.end() ? empty : found->second;
  }
  int linkCount(int id) const { return int(links(id).size()); }
  int firstLink(int id) const {
    const Links& list = links(id);
    return list.empty() ? -1 : *list.begin();
  }
  const std::map<int, Links>& nodes() const { return m_nodes; }
  bool isLeaf(int id) const { return m_leaves.count(id) > 0; }
  int leafType(int id) const {
    const auto found = m_leaves.find(id);
    return found == m_leaves.end() ? 0 : found->second;
  }
  void setLeafType(int id, int type) { m_leaves[id] = type; }
  void remove(int id) {
    const auto found = m_nodes.find(id);
    if (found == m_nodes.end()) return;
    for (const int other : found->second) m_nodes[other].erase(id);
    m_nodes.erase(found);
  }

private:
  std::map<int, Links> m_nodes;
  std::map<int, int> m_leaves;
};

bool hasPinned(const Bone* bone, const Bone* previous) {
  if (!bone) return false;
  if (bone->getPinnedStatus() != Bone::FREE) return true;
  if (bone->getParent() && bone->getParent() != previous &&
      hasPinned(bone->getParent(), bone))
    return true;
  for (int index = 0; index < bone->getChildCount(); ++index)
    if (bone->getChild(index) != previous &&
        hasPinned(bone->getChild(index), bone))
      return true;
  return false;
}

bool insertsBone(const Bone* bone, const Bone* previous, bool propagate) {
  const bool isHandle = previous == nullptr;
  const bool isChild  = previous && previous == bone->getParent();
  const bool isFree   = bone->getPinnedStatus() == Bone::FREE;
  if (isHandle) return true;
  if (isChild) return !isFree || propagate;
  if (bone->getPinnedStatus() == Bone::TEMP_PINNED) {
    for (int index = 0; index < bone->getChildCount(); ++index)
      if (bone->getChild(index) != previous &&
          hasPinned(bone->getChild(index), bone))
        return false;
    return true;
  }
  return isFree && propagate;
}

// addToActiveChain: the bones between the grabbed one and the pinned ones.
bool addToActiveChain(ChainGraph& chain, const Bone* bone,
                      const Bone* previous) {
  if (!bone) return false;
  const bool isHandle = previous == nullptr;
  const bool isChild  = previous && previous == bone->getParent();
  const bool isFree   = bone->getPinnedStatus() == Bone::FREE;
  bool propagate      = false;
  if (!isChild && isFree && bone->getParent())
    propagate |= addToActiveChain(chain, bone->getParent(), bone);
  if (isHandle || isFree)
    for (int index = 0; index < bone->getChildCount(); ++index)
      if (bone->getChild(index) != previous)
        propagate |= addToActiveChain(chain, bone->getChild(index), bone);
  if (insertsBone(bone, previous, propagate)) {
    const int id = chain.touch(bone->getColumnIndex());
    if (!isFree)
      chain.setLeafType(id, bone->getPinnedStatus() == Bone::TEMP_PINNED
                                ? ChainGraph::Temp
                                : ChainGraph::Pinned);
    else if (!isChild && bone->getParent() &&
             !chain.isNode(bone->getParent()->getColumnIndex()))
      chain.setLeafType(id, ChainGraph::Temp);
    if (previous) chain.link(previous->getColumnIndex(), id);
  }
  return isHandle || !isFree || propagate;
}

struct Joint final {
  Bone* bone     = nullptr;
  Bone* previous = nullptr;
  double sign    = 1;
  double offset  = 0;
};

struct Solver final {
  Skeleton skeleton;
  IKEngine engine;
  std::vector<Joint> joints;
  bool valid          = false;
  TStageObject* foot  = nullptr;
  TStageObject* first = nullptr;
  bool frameOnNewPin  = false;
  TAffine footPlacement;
};

bool isParentOf(const Skeleton& skeleton, int column, int child) {
  const Bone* bone      = skeleton.getBoneByColumnIndex(column);
  const Bone* childBone = skeleton.getBoneByColumnIndex(child);
  return bone && childBone && childBone->getParent() == bone;
}

void markEnds(const Skeleton& skeleton, ChainGraph& chain) {
  for (const auto& node : chain.nodes()) {
    const int id = node.first;
    if (!(chain.leafType(id) & (ChainGraph::Pinned | ChainGraph::Temp)))
      continue;
    int type = 0;
    for (const int other : node.second) {
      const int end = isParentOf(skeleton, other, id) ? ChainGraph::ChildEnd
                                                      : ChainGraph::ParentEnd;
      if (type == 0)
        type = end;
      else if (type != end) {
        type = 0;
        break;
      }
    }
    chain.setLeafType(id, chain.leafType(id) | type);
  }
}

int chooseFoot(ChainGraph& chain, const Skeleton& skeleton) {
  int foot = -1;
  for (const auto& node : chain.nodes())
    if (chain.isLeaf(node.first) &&
        ((chain.leafType(node.first) & ChainGraph::Pinned) || foot < 0))
      foot = node.first;
  if (foot < 0 || !chain.isNode(foot)) return -1;
  // A chain descending from a pinned foot keeps the whole foot still.
  if (chain.linkCount(foot) == 1 &&
      (chain.leafType(foot) & ChainGraph::Pinned)) {
    const int next = chain.firstLink(foot);
    if (isParentOf(skeleton, foot, next)) {
      chain.remove(foot);
      foot = next;
      chain.setLeafType(foot, 3);
    }
  }
  return foot;
}

double jointSign(const ChainGraph& chain, const Bone* previous,
                 const Bone* bone, int id, std::size_t done) {
  if (previous) return previous->getParent() == bone ? -1 : 1;
  if (done == 1) return chain.leafType(id) & ChainGraph::ChildEnd ? -1 : 1;
  return chain.leafType(id) & ChainGraph::ParentEnd ? -1 : 1;
}

// "Reverse" the chain from the foot to suit the IKEngine convention.
std::vector<Joint> orderJoints(Skeleton& skeleton, const ChainGraph& chain,
                               int foot) {
  std::vector<Joint> joints;
  std::vector<std::pair<int, Bone*>> stack{{foot, nullptr}};
  std::vector<int> done;
  while (!stack.empty()) {
    Bone* bone     = skeleton.getBoneByColumnIndex(stack.back().first);
    Bone* previous = stack.back().second;
    stack.pop_back();
    for (;;) {
      const int id = bone->getColumnIndex();
      done.push_back(id);
      const double sign = jointSign(chain, previous, bone, id, done.size());
      ChainGraph::Links links = chain.links(id);
      for (const int seen : done) links.erase(seen);
      if (links.empty()) {
        joints.push_back({bone, previous, sign});
        break;
      }
      auto it    = links.begin();
      Bone* next = skeleton.getBoneByColumnIndex(*it++);
      for (; it != links.end(); ++it) stack.push_back({*it, previous});
      if (links.size() > 1 ||
          (previous && next && previous->getParent() == bone &&
           next->getParent() == bone)) {
        bone = next;
      } else {
        joints.push_back({bone, previous, sign});
        previous = bone;
        bone     = next;
      }
    }
  }
  return joints;
}

int handleColumn(ChainGraph& chain, const Skeleton& skeleton, int handle) {
  if (chain.linkCount(handle) == 1) {
    const int next = chain.firstLink(handle);
    if (isParentOf(skeleton, handle, next)) {
      chain.remove(handle);
      return next;
    }
  }
  return handle;
}

bool feedEngine(Solver& solver, int handle, const TPointD& grab) {
  solver.engine.setRoot(solver.joints[0].bone->getCenter());
  for (std::size_t index = 1; index < solver.joints.size(); ++index) {
    int parent = -1;
    for (std::size_t other = 0; other < index && parent < 0; ++other)
      if (solver.joints[other].bone == solver.joints[index].previous)
        parent = int(other);
    if (parent < 0) return false;
    solver.engine.addJoint(solver.joints[index].bone->getCenter(), parent);
    if (solver.joints[index].bone->getPinnedStatus() != Bone::FREE)
      solver.engine.lock(int(index));
  }
  for (std::size_t index = 0; index < solver.joints.size(); ++index)
    if (solver.joints[index].bone->getColumnIndex() == handle) {
      solver.engine.addJoint(grab, int(index));
      return true;
    }
  return false;
}

// computeIHateIK: the pin holding the frame and, when the frame starts it,
// the pin whose captured placement the correction adjusts.
void findFeet(Solver& solver, int frame) {
  std::vector<TStageObject*> objects;
  for (int index = 0; index < solver.skeleton.getBoneCount(); ++index)
    objects.push_back(solver.skeleton.getBone(index)->getStageObject());
  const auto pinnedAt = [&objects](int at) -> TStageObject* {
    for (TStageObject* object : objects)
      if (object->getPinnedRangeSet()->isPinned(at)) return object;
    return nullptr;
  };
  solver.foot = pinnedAt(frame);
  if (!solver.foot) return;
  const auto* range = solver.foot->getPinnedRangeSet()->getRange(frame);
  if (!range || range->first != frame) return;
  solver.frameOnNewPin = true;
  solver.first         = solver.foot;
  for (int before = frame - 1; before >= 0;) {
    TStageObject* previous = pinnedAt(before);
    if (!previous) break;
    solver.first = previous;
    before       = previous->getPinnedRangeSet()->getRange(before)->first - 1;
  }
  solver.footPlacement = solver.foot->getPlacement(frame);
}

void initEngine(Solver& solver, int column, const TPointD& grab, int frame) {
  ChainGraph chain;
  addToActiveChain(chain, solver.skeleton.getBoneByColumnIndex(column),
                   nullptr);
  markEnds(solver.skeleton, chain);
  const int foot = chooseFoot(chain, solver.skeleton);
  if (foot < 0) return;
  const int handle = handleColumn(chain, solver.skeleton, column);
  solver.joints    = orderJoints(solver.skeleton, chain, foot);
  if (solver.joints.empty() || !feedEngine(solver, handle, grab)) return;
  for (std::size_t index = 0; index < solver.joints.size(); ++index) {
    Joint& joint = solver.joints[index];
    const double angle =
        joint.bone->getStageObject()->getParam(TStageObject::T_Angle, frame);
    joint.offset =
        joint.sign * solver.engine.getJointAngle(int(index)) - angle * Radians;
  }
  findFeet(solver, frame);
  solver.valid = true;
}

// ------------------------------------------------------------ request

struct Request final {
  TStageObject* effector = nullptr;
  int column             = 0;
  int frame              = 0;
  TPointD target;  // stage units
  TPointD grab;    // stage units
  int maxDrags       = 1;
  double maxResidual = 0;
  TDoubleKeyframe::Type type;
};

TPointD stagePoint(const QJsonObject& point) {
  return TPointD(point.value("x").toDouble(), point.value("y").toDouble()) *
         Stage::inch;
}

Request readIkRequest(Document& document, const QJsonObject& params) {
  Request request;
  TXshColumn* column =
      document.column(requiredString(params, "effector_column_id"));
  request.column   = column->getIndex();
  request.effector = document.scene->getXsheet()->getStageObject(
      TStageObjectId::ColumnId(request.column));
  request.frame       = params.value("frame").toInt();
  request.target      = stagePoint(params.value("target").toObject());
  request.maxDrags    = params.value("max_drags").toInt(1);
  request.maxResidual = params.value("max_residual_inch").toDouble();
  request.type        = params.value("new_key_interpolation") == "constant"
                            ? TDoubleKeyframe::Constant
                            : TDoubleKeyframe::Linear;
  return request;
}

void requireJoint(ToonzScene& scene, TStageObject& object) {
  requireAutomationUnlocked(scene, object);
  if (object.getOffsetLayerCount() != 0)
    throw Error("unsupported_target",
                "An IK joint with offset layers would be written as base "
                "rotation and be offset again.",
                {{"reason", "offset_layers"}});
  const TDoubleParam& rotation = *object.getParam(TStageObject::T_Angle);
  if (rotation.isEditorLocked())
    throw Error("locked", "A joint's rotation is locked.");
  for (int index = 0; index < rotation.getKeyframeCount(); ++index)
    if (!TDoubleKeyframe::isKeyframeBased(rotation.getKeyframe(index).m_type))
      throw Error("unsupported_interpolation",
                  "A joint's rotation has an expression, file or "
                  "similar-shape segment.",
                  {{"reason", "non_keyframe_segment"}});
}

struct Outcome final {
  std::vector<double> before;
  std::vector<double> after;
  TPointD effector;
  double residual = 0;
  int drags       = 0;
};

Outcome solve(Solver& solver, const Request& request) {
  Outcome outcome;
  const int last = solver.engine.getJointCount() - 1;
  for (int drag = 1; drag <= request.maxDrags; ++drag) {
    TPointD target = request.target;
    solver.engine.drag(target);
    outcome.drags    = drag;
    outcome.effector = solver.engine.getJoint(last);
    outcome.residual = norm(outcome.effector - request.target) / Stage::inch;
    if (outcome.residual <= ConvergedInch) break;
  }
  for (std::size_t index = 0; index < solver.joints.size(); ++index) {
    const Joint& joint = solver.joints[index];
    const double old   = joint.bone->getStageObject()
                             ->getParam(TStageObject::T_Angle)
                             ->getValue(request.frame);
    double theta =
        (joint.sign * solver.engine.getJointAngle(int(index)) - joint.offset) /
        Radians;
    if (std::abs(theta - old) > 180) theta += (theta < old ? 1 : -1) * 360;
    outcome.before.push_back(old);
    outcome.after.push_back(theta);
  }
  return outcome;
}

QJsonObject planJson(Document& document, const Solver& solver,
                     const Outcome& outcome) {
  QJsonArray joints;
  for (std::size_t index = 0; index < solver.joints.size(); ++index) {
    TStageObject* object = solver.joints[index].bone->getStageObject();
    joints.append(QJsonObject{
        {"column_id",
         document.idForColumn(document.scene->getXsheet()->getColumn(
             object->getId().getIndex()))},
        {"rotation_before", outcome.before[index]},
        {"rotation_after", outcome.after[index]}});
  }
  const TPointD effector = outcome.effector * (1.0 / Stage::inch);
  return {{"joints", joints},
          {"effector_stage_after",
           QJsonObject{{"x", effector.x}, {"y", effector.y}}},
          {"residual_inch", outcome.residual},
          {"converged", outcome.residual <= ConvergedInch},
          {"drags_used", outcome.drags},
          {"foot_correction", solver.frameOnNewPin && solver.first},
          {"joint_limits", "none"}};
}

void writeRotation(TDoubleParam& rotation, int frame, double value,
                   TDoubleKeyframe::Type type) {
  AnimationCurveEdit edit;
  edit.defaultValue = rotation.getDefaultValue();
  edit.cycle        = rotation.isCycleEnabled();
  bool found        = false;
  for (int index = 0; index < rotation.getKeyframeCount(); ++index) {
    TDoubleKeyframe key = rotation.getKeyframe(index);
    if (key.m_frame == frame) {
      key.m_value = value;
      found       = true;
    }
    edit.keys.push_back(key);
  }
  if (!found) {
    TDoubleKeyframe key(frame, value);
    key.m_type          = type;
    key.m_isKeyframe    = true;
    key.m_linkedHandles = true;
    edit.keys.push_back(key);
    std::sort(edit.keys.begin(), edit.keys.end());
  }
  applyAnimationCurveEdit(rotation, edit);
}

// IKTool::apply's correction on a pin's first frame: the first pin's
// captured placement changes so the foot stays where it was.
void correctFoot(Context& context, ToonzScene& scene, Solver& solver,
                 int frame) {
  TStageObject* root = solver.skeleton.getRootBone()->getStageObject();
  root->setStatus(TStageObject::XY);
  automationRefreshPlacements(scene);
  const TAffine rootBase = root->getPlacement(frame);
  root->setStatus(TStageObject::IK);
  automationRefreshPlacements(scene);
  TPinnedRangeSet* set  = solver.first->getPinnedRangeSet();
  const TAffine oldFoot = solver.foot->getPlacement(frame);
  const TAffine correct =
      rootBase.inv() * solver.footPlacement * oldFoot.inv() * rootBase;
  set->setPlacement(automationCanonicalPlacement(
      context.scratchDirectory(), correct * set->getPlacement()));
  automationRefreshPlacements(scene);
  const TAffine check =
      solver.footPlacement.inv() * solver.foot->getPlacement(frame);
  if (!check.isIdentity(0.01))
    throw Error("native_error", "The foot moved after the IK correction.");
}

QJsonValue applyIk(Context& context, const QJsonObject& params) {
  auto& document        = automationRigDocument(context, params);
  auto& scene           = *document.scene;
  const Request request = readIkRequest(document, params);
  automationRefreshPlacements(scene);
  Solver solver;
  solver.skeleton.build(scene.getXsheet(), request.frame, request.column);
  const Bone* grabbed = solver.skeleton.getBoneByColumnIndex(request.column);
  if (!grabbed) throw Error("native_error", "The native skeleton is empty.");
  const auto grab     = params.value("grab_point").toObject();
  const TPointD point = grab.value("kind") == "local"
                            ? request.effector->getPlacement(request.frame) *
                                  stagePoint(grab.value("point").toObject())
                            : grabbed->getCenter();
  initEngine(solver, request.column, point, request.frame);
  if (!solver.valid)
    throw Error("unsupported_target",
                "No IK chain runs from this column to a pinned bone.",
                {{"reason", "no_chain"}});
  for (const Joint& joint : solver.joints)
    requireJoint(scene, *joint.bone->getStageObject());
  const Outcome outcome = solve(solver, request);
  QJsonObject full      = planJson(document, solver, outcome);
  full.insert("frame", request.frame);
  full.insert("target", params.value("target"));
  full.insert("grab_point", grab);
  const Plan plan{full, planDigest(full), {}};
  ConsequenceRequest consequences;
  consequences.dryRun     = params.value("dry_run").toBool(false);
  consequences.planDigest = params.value("plan_digest").toString();
  QJsonObject result      = planJson(document, solver, outcome);
  result.insert("plan_digest", plan.digest);
  result.insert("dry_run", consequences.dryRun);
  const TStageObject* root = solver.skeleton.getRootBone()->getStageObject();
  result.insert("ik_enabled", (root->getStatus() & TStageObject::STATUS_MASK) ==
                                  TStageObject::IK);
  if (consequences.dryRun) return result;
  requireAcceptedPlan(plan, consequences);
  if (outcome.residual > request.maxResidual)
    throw Error("invalid_params",
                "The solved effector misses the target by more than "
                "max_residual_inch.",
                {{"reason", "residual"},
                 {"residual_inch", outcome.residual},
                 {"plan_digest", plan.digest}});
  context.markMutationStarted();
  for (std::size_t index = 0; index < solver.joints.size(); ++index)
    writeRotation(*solver.joints[index].bone->getStageObject()->getParam(
                      TStageObject::T_Angle),
                  request.frame, outcome.after[index], request.type);
  automationRefreshPlacements(scene);
  if (solver.frameOnNewPin && solver.first)
    correctFoot(context, scene, solver, request.frame);
  return result;
}

}  // namespace

QJsonArray rigIkOperations() {
  QJsonArray catalog;
  const auto id = automationIdSchema();
  const QJsonObject coordinate{
      {"type", "number"}, {"minimum", -1000}, {"maximum", 1000}};
  const QJsonObject point = automationStrictSchema(
      {{"x", coordinate}, {"y", coordinate}}, {"x", "y"});
  const QJsonObject handle = automationStrictSchema(
      {{"kind", QJsonObject{{"const", "handle"}}}}, {"kind"});
  const QJsonObject local = automationStrictSchema(
      {{"kind", QJsonObject{{"const", "local"}}}, {"point", point}},
      {"kind", "point"});
  addAutomationRigTool(
      catalog, "rig.ik.apply",
      "Pose a column chain with the Skeleton tool's IK: drag a grab point on "
      "the effector toward a stage target, keeping pinned bones still, and "
      "key the joint rotations at a frame. dry_run returns the solved plan "
      "and its digest; joints have no limits.",
      {{"effector_column_id", id},
       {"frame",
        QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 1000000}}},
       {"target", point},
       {"grab_point", QJsonObject{{"oneOf", QJsonArray{handle, local}}}},
       {"max_drags",
        QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 8}}},
       {"max_residual_inch",
        QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
       {"new_key_interpolation",
        QJsonObject{{"type", "string"},
                    {"enum", QJsonArray{"linear", "constant"}}}},
       {"dry_run", QJsonObject{{"type", "boolean"}}},
       {"plan_digest",
        QJsonObject{{"type", "string"}, {"pattern", "^sha256:[0-9a-f]{64}$"}}}},
      {"effector_column_id", "frame", "target", "grab_point", "max_drags",
       "max_residual_inch", "new_key_interpolation"},
      true);
  return catalog;
}

QJsonValue executeRigIk(Context& context, const QString& method,
                        const QJsonObject& params) {
  if (method == "rig.ik.apply") return applyIk(context, params);
  return executeRigBake(context, method, params);
}

}  // namespace GroundzeroAutomation
