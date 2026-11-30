#include "automation.h"
#include "automation_fx.h"
#include "automation_fx_profile.h"
#include "automation_fx_color.h"
#include "automation_fx_cache.h"
#include "automation_fx_particles.h"
#include "automation_fx_seexpr.h"
#include "automation_resources.h"
#include "tnotanimatableparam.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tmacrofx.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "trasterfx.h"
#include "toonz/fxdag.h"
#include "toonz/scenefx.h"
#include "toonz/stageunits.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

// The placement of effects that consume the composited Xsheet node.
constexpr int kXsheetPlacement = -1;

// Auto matte fills over, and tile repeats, the whole box of its Source: the
// box, in the effect's render pixels, may hold at most this many (w8-fx-families
// S9b).
constexpr double kMaximumSourceBoxPixels = 4.0 * 1024 * 1024;
// The tolerance of isAlmostIsotropic (stdfx/stdfx.cpp), by which an effect
// decides whether the host may hand it the placement unchanged.
constexpr double kIsotropicTolerance = 0.001;

// The largest factor by which the affine scales any direction. A host that
// cannot hand an effect its affine renders it at TScale(spectralNorm), and an
// effect that can uses sqrt|det|, which never exceeds the spectral norm.
double spectralNorm(const TAffine& affine) {
  const double squares = affine.a11 * affine.a11 + affine.a12 * affine.a12 +
                         affine.a21 * affine.a21 + affine.a22 * affine.a22;
  const double det     = affine.det();
  return std::sqrt(
      (squares + std::sqrt(std::max(0.0, squares * squares - 4 * det * det))) /
      2);
}

QJsonValue finite(double value) {
  return std::isfinite(value) ? QJsonValue(value) : QJsonValue();
}

// The affines with which the scene builder hands effects their input: the
// camera DPI and placement times the placement of one upstream column.
class RenderGeometry final {
public:
  RenderGeometry(ToonzScene& scene, int width, int height)
      : m_sheet(scene.getXsheet()), m_width(width), m_height(height) {}

  double scale(TFx* fx, int frame) {
    double result = 0;
    for (const TAffine& affine : affines(fx, frame))
      result = std::max(result, spectralNorm(affine));
    return result;
  }

  // The smallest determinant among the placements an effect that handles
  // only isotropic affines (isAlmostIsotropic, 0.001) would receive as they
  // are. The host hands any other placement over as a plain scale with a
  // positive determinant, so those are not mirrored for the effect. Infinity
  // when no placement reaches the effect unchanged.
  double minimumIsotropicDeterminant(TFx* fx, int frame) {
    double result = std::numeric_limits<double>::infinity();
    for (const TAffine& affine : affines(fx, frame))
      if (affine.isIsotropic(kIsotropicTolerance))
        result = std::min(result, affine.det());
    return result;
  }

  // The determinants of the affines fx can inherit at frame: the lowest and
  // highest, and the smallest magnitude. `any` is false for a column behind
  // the camera, which inherits none.
  struct Determinants final {
    bool any         = false;
    double lowest    = std::numeric_limits<double>::infinity();
    double highest   = -std::numeric_limits<double>::infinity();
    double magnitude = std::numeric_limits<double>::infinity();
  };

  Determinants determinants(TFx* fx, int frame) {
    Determinants result;
    for (const TAffine& affine : affines(fx, frame)) {
      const double det = affine.det();
      result.any       = true;
      result.lowest    = std::min(result.lowest, det);
      result.highest   = std::max(result.highest, det);
      result.magnitude = std::min(result.magnitude, std::fabs(det));
    }
    return result;
  }

private:
  TXsheet* m_sheet;
  int m_width;
  int m_height;
  std::map<TFx*, std::set<int>> m_placements;

  // Upstream column indexes whose placement fx can inherit; an effect after
  // the Xsheet node inherits none, only the camera.
  const std::set<int>& placements(TFx* fx) {
    const auto found = m_placements.find(fx);
    if (found != m_placements.end()) return found->second;
    std::set<int> result;
    if (auto* column = dynamic_cast<TColumnFx*>(fx)) {
      if (column->getXshColumn() && column->getXshColumn()->isPreviewVisible())
        result.insert(column->getColumnIndex());
    } else if (dynamic_cast<TXsheetFx*>(fx)) {
      result.insert(kXsheetPlacement);
    } else {
      for (int index = 0; index < fx->getInputPortCount(); ++index)
        if (TFx* input = fx->getInputPort(index)->getFx()) {
          const std::set<int>& inherited = placements(input);
          result.insert(inherited.begin(), inherited.end());
        }
    }
    return m_placements[fx] = result;
  }

  TAffine camera(int frame) const {
    TStageObject* object = m_sheet->getStageObject(
        m_sheet->getStageObjectTree()->getCurrentCameraId());
    const TDimensionD size  = object->getCamera()->getSize();
    const TAffine dpi       = TScale(m_width / (Stage::inch * size.lx),
                                     m_height / (Stage::inch * size.ly));
    const TAffine placement = object->getPlacement(frame) *
                              TScale((1000 + object->getZ(frame)) / 1000);
    return dpi * placement.inv();
  }

  // getColumnPlacement() without creating stage objects: a read-only user
  // scene may omit them, and a preflight must not add any. A missing column
  // object places as a default one under the table.
  bool columnPlacement(TAffine& result, int frame, int column) const {
    TStageObjectTree* tree = m_sheet->getStageObjectTree();
    TStageObject* camera =
        tree->getStageObject(tree->getCurrentCameraId(), false);
    if (!camera) return false;
    if (tree->getStageObject(TStageObjectId::ColumnId(column), false))
      return getColumnPlacement(result, m_sheet, frame, column, false);
    TStageObject* table = tree->getStageObject(TStageObjectId::TableId, false);
    return TStageObject::perspective(
        result, camera->getPlacement(frame), camera->getZ(frame),
        table ? table->getPlacement(frame) : TAffine(),
        table ? table->getZ(frame) : 0, table ? table->getGlobalNoScaleZ() : 0);
  }

  std::vector<TAffine> affines(TFx* fx, int frame) {
    const TAffine view = camera(frame);
    std::vector<TAffine> result;
    for (int placement : placements(fx)) {
      TAffine column;
      // A column behind the camera renders nothing through fx.
      if (placement != kXsheetPlacement &&
          !columnPlacement(column, frame, placement))
        continue;
      result.push_back(view * column);
    }
    return result;
  }
};

// Effects the current output renders, in first-visit order. A disabled
// effect renders only its preferred input, as the scene builder does.
void collectRendered(TFx* fx, FxDag* graph, std::set<TFx*>& seen,
                     std::vector<TFx*>& order) {
  if (!fx || !seen.insert(fx).second) return;
  if (dynamic_cast<TXsheetFx*>(fx)) {
    // The order of the provenance rows, and of the first failing check, must
    // not be the address order of the terminal set.
    for (TFx* terminal : graph->getTerminalFxs()->orderedFxs())
      collectRendered(terminal, graph, seen, order);
    return;
  }
  if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx)) {
    if (wrapper->getXshColumn()->isPreviewVisible() &&
        wrapper->getAttributes()->isEnabled() &&
        wrapper->getZeraryFx()->getAttributes()->isEnabled())
      order.push_back(fx);
    return;
  }
  if (dynamic_cast<TColumnFx*>(fx)) return;
  if (!fx->getAttributes()->isEnabled()) {
    if (fx->getInputPortCount() > 0)
      collectRendered(fx->getInputPort(fx->getPreferredInputPort())->getFx(),
                      graph, seen, order);
    return;
  }
  order.push_back(fx);
  for (int index = 0; index < fx->getInputPortCount(); ++index)
    collectRendered(fx->getInputPort(index)->getFx(), graph, seen, order);
}

std::vector<TFx*> renderedEffects(ToonzScene& scene) {
  FxDag* graph = scene.getXsheet()->getFxDag();
  TFx* output  = graph->getCurrentOutputFx();
  std::set<TFx*> seen;
  std::vector<TFx*> order;
  if (output && output->getInputPortCount() == 1)
    collectRendered(output->getInputPort(0)->getFx(), graph, seen, order);
  return order;
}

// The effects whose parameters a rendered node evaluates: a macro's members,
// a generator column's effect, or the node itself.
std::vector<TFx*> evaluatedEffects(TFx* node) {
  if (auto* macro = dynamic_cast<TMacroFx*>(node)) {
    std::vector<TFx*> members;
    for (const auto& member : macro->getFxs())
      members.push_back(member.getPointer());
    return members;
  }
  if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(node))
    return {wrapper->getZeraryFx()};
  return {node};
}

double extentValue(TFx* fx, const std::string& name, int frame) {
  TParam* param = fx->getParams()->getParam(name);
  if (auto* number = dynamic_cast<TDoubleParam*>(param))
    return std::fabs(number->getValue(frame));
  if (auto* point = dynamic_cast<TPointParam*>(param)) {
    const TPointD value = point->getValue(frame);
    return std::max(std::fabs(value.x), std::fabs(value.y));
  }
  throw Error("internal_error",
              "An extent parameter is neither a number nor a point.");
}

struct Frames final {
  int start;
  int end;
  int step;
};

class Preflight final {
public:
  Preflight(Document& document, int width, int height, const Frames& frames)
      : m_document(document)
      , m_geometry(*document.scene, width, height)
      , m_frames(frames)
      , m_width(width)
      , m_height(height) {}

  static bool known(const std::string& id) { return checks().count(id) > 0; }

  QJsonArray run() {
    QJsonArray provenance;
    for (TFx* node : renderedEffects(*m_document.scene))
      for (TFx* effect : evaluatedEffects(node)) {
        const QJsonObject identity = identify(node, effect);
        check(node, effect, identity);
        QJsonObject entry = automationFxProvenance(effect);
        if (effect->getFxType() == "STD_particlesFx")
          entry.insert("particles", particleBlock(node, effect, identity));
        const QJsonObject colour = automationColorProvenance(
            effect, m_frames.start, m_frames.end, m_frames.step);
        for (auto field = colour.begin(); field != colour.end(); ++field)
          entry.insert(field.key(), field.value());
        const QJsonObject procedure = automationProcedureProvenance(effect);
        for (auto field = procedure.begin(); field != procedure.end(); ++field)
          entry.insert(field.key(), field.value());
        for (auto field = identity.begin(); field != identity.end(); ++field)
          entry.insert(field.key(), field.value());
        provenance.append(entry);
      }
    return provenance;
  }

  // The checks of one node whether or not the current output renders it, and
  // its fx_provenance row (the particle bake).
  QJsonObject runNode(TFx* node) {
    QJsonObject entry;
    for (TFx* effect : evaluatedEffects(node)) {
      const QJsonObject identity = identify(node, effect);
      check(node, effect, identity);
      entry = automationFxProvenance(effect);
      if (effect->getFxType() == "STD_particlesFx")
        entry.insert("particles", particleBlock(node, effect, identity));
      for (auto field = identity.begin(); field != identity.end(); ++field)
        entry.insert(field.key(), field.value());
    }
    return entry;
  }

private:
  Document& m_document;
  RenderGeometry m_geometry;
  Frames m_frames;
  int m_width;
  int m_height;
  // The determinants a particle node's placement takes over the rendered
  // frames, and the widest drawing its artwork exposes.
  struct ParticleFacts final {
    double lowest  = std::numeric_limits<double>::infinity();
    double highest = -std::numeric_limits<double>::infinity();
    double widest  = -1;
  };
  std::map<TFx*, ParticleFacts> m_particles;

  QJsonObject identify(TFx* node, TFx* effect) {
    QJsonObject identity{{"fx_id", m_document.idForFx(node)}};
    if (dynamic_cast<TMacroFx*>(node))
      identity.insert("member_key", QString::fromStdWString(effect->getFxId()));
    return identity;
  }

  // A named check of the profile table (AutomationFxTypeProfile::preflight):
  // the node, its evaluated effect, the frame and the refusal details.
  using NamedCheck = void (Preflight::*)(TFx* node, TFx* effect, int frame,
                                         const QJsonObject& identity);

  // The checks the table may name. A family that adds a reason adds its own
  // member function and one row here.
  static const std::map<std::string, NamedCheck>& checks() {
    static const std::map<std::string, NamedCheck> named{
        {"positive_determinant", &Preflight::requirePositiveDeterminant},
        {"boundary_blur_extent", &Preflight::requireBoundaryBlurExtent},
        {"blend_back_input", &Preflight::requireBlendBack},
        {"reference_port_open", &Preflight::requireReferenceOpen},
        {"source_box_pixels", &Preflight::requireSourceBox},
        {"missing_font", &Preflight::requireInstalledFont},
        {"particles", &Preflight::requireParticles},
        {"particle_cache", &Preflight::requireParticleCache},
        {"resource_frame_missing", &Preflight::requireResourceFrame},
        {"seexpr_program", &Preflight::requireRunnableProgram}};
    return named;
  }

  static NamedCheck namedCheck(const std::string& id) {
    const auto found = checks().find(id);
    if (found == checks().end())
      throw Error("internal_error",
                  "An FX profile row names an unknown render preflight check.",
                  {{"check", QString::fromStdString(id)}});
    return found->second;
  }

  void check(TFx* node, TFx* effect, const QJsonObject& identity) {
    const std::string type = effect->getFxType();
    const auto extents     = automationFxExtents(type);
    std::vector<NamedCheck> named;
    for (const std::string& id : automationFxPreflightChecks(type))
      named.push_back(namedCheck(id));
    if (extents.empty() && named.empty()) return;
    for (int frame = m_frames.start; frame <= m_frames.end;
         frame += m_frames.step) {
      const double scale = m_geometry.scale(node, frame);
      for (const AutomationFxExtent& extent : extents)
        requireExtent(effect, extent, frame, scale, identity);
      for (NamedCheck check : named)
        (this->*check)(node, effect, frame, identity);
    }
  }

  void requireExtent(TFx* effect, const AutomationFxExtent& extent, int frame,
                     double scale, QJsonObject details) {
    const double pixels = extent.coefficient *
                          extentValue(effect, extent.parameter, frame) * scale;
    if (pixels <= extent.maximumPixels) return;
    details.insert("reason", "extent");
    details.insert("parameter", QString::fromStdString(extent.parameter));
    details.insert("frame", frame);
    details.insert("extent_px", finite(pixels));
    details.insert("max_px", extent.maximumPixels);
    throw Error("fx_preflight_failed",
                "An effect would pad its input beyond the pixel extent limit; "
                "lower the parameter, the output size or the camera zoom.",
                details);
  }

  // An EXR AOV reads frame + frameOffset of its resource: a sequence must
  // hold that frame, and the effect must name a resource at all.
  void requireResourceFrame(TFx*, TFx* effect, int frame,
                            const QJsonObject& identity) {
    TParamContainer* params = effect->getParams();
    auto* file   = dynamic_cast<TStringParam*>(params->getParam("exrFile"));
    auto* offset = dynamic_cast<TIntParam*>(params->getParam("frameOffset"));
    if (!file || !offset)
      throw Error("internal_error", "The EXR AOV lacks its file parameters.");
    const QString path            = QString::fromStdWString(file->getValue());
    const std::vector<int> frames = automationResourceFramesAt(path);
    const int read                = frame + offset->getValue();
    const bool held = !path.isEmpty() &&
                      (frames.empty() ||
                       std::binary_search(frames.begin(), frames.end(), read));
    if (held) return;
    QJsonObject details = identity;
    details.insert("reason", "resource_frame_missing");
    details.insert("frame", frame);
    details.insert("resource_frame", read);
    details.insert("resource", automationResourceReadBack(path));
    throw Error("fx_preflight_failed",
                path.isEmpty()
                    ? "The EXR AOV names no resource; set exrFile to one."
                    : "The EXR AOV would read a frame its resource does not "
                      "hold; change frameOffset or the frame range.",
                details);
  }

  void requirePositiveDeterminant(TFx* node, TFx*, int frame,
                                  const QJsonObject& identity) {
    QJsonObject details      = identity;
    const double determinant =
        m_geometry.minimumIsotropicDeterminant(node, frame);
    if (determinant > 0) return;
    details.insert("reason", "positive_determinant");
    details.insert("frame", frame);
    details.insert("determinant", finite(determinant));
    throw Error("fx_preflight_failed",
                "This effect would receive a mirrored or singular placement "
                "within its isotropic tolerance; enlarge the scale of the "
                "column or camera, or unmirror it.",
                details);
  }

  // Cel boundary blur pads its input by its amount once per repeat
  // (celboundaryblurfx.cpp): amount * max(repeats, 1) * scale pixels.
  void requireBoundaryBlurExtent(TFx* node, TFx* effect, int frame,
                                 const QJsonObject& identity) {
    const double repeats =
        std::max(1.0, std::floor(extentValue(effect, "repeats", frame) + 0.5));
    requireExtent(effect, {"amount", repeats, 1024}, frame,
                  m_geometry.scale(node, frame), identity);
  }

  // The ino blends draw Fore onto an uncleared tile while Back is open
  // (stdfx/ino_common.cpp), so their pixels would be undefined: a render with
  // Back open is refused (w8-fx-families S9a).
  void requireBlendBack(TFx*, TFx* effect, int frame,
                        const QJsonObject& identity) {
    TFxPort* back = effect->getInputPort("Back");
    if (back && back->isConnected()) return;
    QJsonObject details = identity;
    details.insert("reason", "missing_input");
    details.insert("port", "Back");
    details.insert("frame", frame);
    throw Error("fx_preflight_failed",
                "This blend needs its Back input: connect it before "
                "rendering, or its pixels are undefined.",
                details);
  }

  // A particle node renders only with artwork it can draw (w8-particles
  // section 3): Texture1 a visible level column with a finite exposure of at
  // most 10000 rows, a first frame that replays at most 2000 ticks, sprites of
  // at most 1024 px, and a nonsingular placement at every rendered frame. The
  // first three are decided at the request's first frame.
  void requireParticles(TFx* node, TFx* effect, int frame,
                        const QJsonObject& identity) {
    QJsonObject details = identity;
    details.insert("frame", frame);
    ParticleFacts& facts = m_particles[node];
    const RenderGeometry::Determinants det =
        m_geometry.determinants(node, frame);
    if (det.any) {
      facts.lowest  = std::min(facts.lowest, det.lowest);
      facts.highest = std::max(facts.highest, det.highest);
    }
    if (frame == m_frames.start) requireParticleAdmission(node, effect, details);
    if (det.any && det.magnitude < kParticleMinimumDeterminant) {
      details.insert("reason", "singular_transform");
      details.insert("determinant", finite(det.magnitude));
      throw Error("fx_preflight_failed",
                  "The particle node's placement is singular at this frame; "
                  "give its column and the camera a scale above zero.",
                  details);
    }
    if (frame > m_frames.start && facts.widest > 0)
      requireSprite(node, effect, frame, details);
  }

  void requireParticleAdmission(TFx* node, TFx* effect, QJsonObject details) {
    const AutomationParticleArtwork artwork = automationParticleArtwork(effect);
    if (!artwork.reason.isEmpty()) {
      details.insert("reason", artwork.reason);
      details.insert("port", "Texture1");
      details.insert("cause", artwork.cause);
      throw Error("fx_preflight_failed",
                  artwork.reason == "missing_input"
                      ? "Connect Texture1 of the particle node to a visible "
                        "level column that exposes a drawing."
                      : "The particle node's artwork must be a level column "
                        "with a finite exposure of at most 10000 rows; a "
                        "generator loops without end.",
                  details);
    }
    const int ticks = automationParticleTicks(effect, m_frames.start);
    if (ticks > kParticleMaximumTicks) {
      details.insert("reason", "simulation_range");
      details.insert("ticks", ticks);
      details.insert("max_ticks", kParticleMaximumTicks);
      throw Error("fx_preflight_failed",
                  "The first rendered frame would replay more than 2000 "
                  "ticks from the node's starting frame; start the render "
                  "nearer to it or raise starting_frame.",
                  details);
    }
    m_particles[node].widest = automationParticleWidestDrawing(artwork);
    requireSprite(node, effect, m_frames.start, details);
  }

  void requireSprite(TFx* node, TFx* effect, int frame, QJsonObject details) {
    const double perUnit = m_geometry.scale(node, frame);
    const int pixels =
        automationParticleSpritePixels(effect, m_particles[node].widest, perUnit);
    if (pixels <= kParticleMaximumSpritePixels) return;
    details.insert("reason", "extent");
    details.insert("parameter", "scale");
    details.insert("widest_units", m_particles[node].widest);
    details.insert("pixels_per_unit", perUnit);
    details.insert("scale_percent", automationParticleMaximumScale(effect));
    details.insert("extent_px", pixels);
    details.insert("max_px", kParticleMaximumSpritePixels);
    throw Error("fx_preflight_failed",
                "A particle sprite would exceed the pixel limit; lower the "
                "particle scale, the output size or the camera zoom.",
                details);
  }

  // A particle cache renders only from a cache and only while the node it was
  // baked from still has the digest it was baked with (w8-particles D-PT-4):
  // otherwise bake and replace again, or remove the cache.
  void requireParticleCache(TFx*, TFx* effect, int frame,
                            const QJsonObject& identity) {
    if (frame != m_frames.start) return;
    QJsonObject details = identity;
    details.insert("frame", frame);
    auto* file =
        dynamic_cast<TStringParam*>(effect->getParams()->getParam("cacheFile"));
    if (!file || file->getValue().empty()) {
      details.insert("reason", "missing_input");
      details.insert("cause", "no_cache");
      throw Error("fx_preflight_failed",
                  "The particle cache effect names no cache: set cacheFile to "
                  "a particle_cache resource or use particles.cache.replace.",
                  details);
    }
    const auto stale = automationParticleCacheStale(effect);
    if (!stale) return;
    details.insert("reason", "cache_stale");
    details.insert("source_fx_id", m_document.idForFx(stale->source));
    details.insert("baked_digest", stale->bakedDigest);
    details.insert("current_digest", stale->currentDigest);
    throw Error("fx_preflight_failed",
                "The particle node this cache was baked from has changed: "
                "bake and replace it again, or remove the cache.",
                details);
  }

  // The `particles` block of one rendered particle node, after its checks.
  QJsonObject particleBlock(TFx* node, TFx* effect,
                            const QJsonObject& identity) {
    AutomationParticleArtwork artwork = automationParticleArtwork(effect);
    if (artwork.column)
      artwork.columnId =
          m_document.idForColumn(artwork.column->getXshColumn());
    const ParticleFacts& facts = m_particles[node];
    const int last =
        m_frames.start +
        (m_frames.end - m_frames.start) / m_frames.step * m_frames.step;
    return automationParticleBlock(
        effect, identity.value("fx_id").toString(), artwork, m_width, m_height,
        m_frames.start, last, std::isfinite(facts.lowest) ? facts.lowest : 0,
        std::isfinite(facts.highest) ? facts.highest : 0);
  }

  // The ino blur's Reference is not admitted: its margin rows reuse the edge
  // row (stdfx/igs_gaussian_blur.cpp), so a render with it connected would
  // differ at the tile edges (w8-fx-families S9b).
  void requireReferenceOpen(TFx*, TFx* effect, int frame,
                            const QJsonObject& identity) {
    TFxPort* reference = effect->getInputPort("Reference");
    if (!reference || !reference->isConnected()) return;
    QJsonObject details = identity;
    details.insert("reason", "port_not_admitted");
    details.insert("port", "Reference");
    details.insert("frame", frame);
    throw Error("fx_preflight_failed",
                "This effect does not admit a Reference input: disconnect it "
                "before rendering.",
                details);
  }

  // A Source box of any size is rendered whole by auto matte and tile; one
  // that is empty or unbounded falls back natively (the matte is the Source's
  // own alpha, the tile passes the Source through) and is not refused.
  void requireSourceBox(TFx* node, TFx* effect, int frame,
                        const QJsonObject& identity) {
    auto* source = effect->getInputPortCount() > 0
                       ? dynamic_cast<TRasterFx*>(
                             effect->getInputPort(0)->getFx())
                       : nullptr;
    TRectD box;
    if (!source || !source->getBBox(frame, box, TRenderSettings()) ||
        box.isEmpty() || box == TConsts::infiniteRectD)
      return;
    if (auto* column = dynamic_cast<TLevelColumnFx*>(source))
      box = automationDpiPlacedBox(column, int(frame), box);
    const double scale  = m_geometry.scale(node, frame);
    const double pixels = box.getLx() * scale * box.getLy() * scale;
    if (!(pixels > kMaximumSourceBoxPixels)) return;
    QJsonObject details = identity;
    details.insert("reason", "source_box");
    details.insert("frame", frame);
    details.insert("box_px", finite(pixels));
    details.insert("max_px", kMaximumSourceBoxPixels);
    throw Error("fx_preflight_failed",
                "This effect renders its whole Source box and the box is "
                "larger than 4 megapixels; crop the Source, lower the output "
                "size or the camera zoom.",
                details);
  }

  // A SeExpr program of a version this worker cannot run stays in the document
  // until fx.seexpr.apply replaces it; a render of it is refused here rather
  // than failed on its first frame (FXR-14 #5).
  void requireRunnableProgram(TFx*, TFx* effect, int frame,
                              const QJsonObject& identity) {
    const QString text = automationSeExprText(effect);
    if (!automationSeExprIsFutureDocument(text)) return;
    QJsonObject details = identity;
    details.insert("reason", "program_unsupported_version");
    details.insert("frame", frame);
    details.insert("document_sha256", automationSeExprSha256(text));
    throw Error("fx_preflight_failed",
                "The effect's SeExpr program is of a version this worker "
                "cannot run; replace it with fx.seexpr.apply before "
                "rendering.",
                details);
  }

  // Fonts are never files: a family or style that is not installed on this
  // host is refused, never substituted (w8-fx-families D-FF-5).
  void requireInstalledFont(TFx*, TFx* effect, int frame,
                            const QJsonObject& identity) {
    const QJsonObject missing = automationFxMissingFont(effect);
    if (missing.isEmpty()) return;
    QJsonObject details = identity;
    details.insert("reason", "missing_font");
    details.insert("frame", frame);
    for (auto field = missing.begin(); field != missing.end(); ++field)
      details.insert(field.key(), field.value());
    throw Error("fx_preflight_failed",
                "The effect's font is not installed on this host; set an "
                "installed font (text.fonts lists them) before rendering.",
                details);
  }
};

}  // namespace

double automationFxRenderScale(ToonzScene& scene, TFx* fx, int width,
                               int height, int frame) {
  return RenderGeometry(scene, width, height).scale(fx, frame);
}

bool isAutomationFxPreflightCheck(const std::string& id) {
  return Preflight::known(id);
}

QJsonObject preflightAutomationParticleNode(Document& document, TFx* node,
                                            int width, int height, int start,
                                            int end) {
  return Preflight(document, width, height, {start, end, 1}).runNode(node);
}

QJsonArray preflightAutomationRender(Document& document, int width, int height,
                                     int start, int end, int step) {
  return Preflight(document, width, height, {start, end, step}).run();
}

}  // namespace GroundzeroAutomation
