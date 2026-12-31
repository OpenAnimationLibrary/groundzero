

#include <tools/modifiers/modifierassistants.h>

// TnzTools includes
#include <tools/tool.h>
#include <tools/artlayer.h>
#include <tools/replicator.h>
#include <tools/vectorassistants.h>

// TnzLib includes
#include <toonz/tapplication.h>
#include <toonz/txshlevelhandle.h>
#include <toonz/txshsimplelevel.h>
#include <toonz/txshlevelcolumn.h>
#include <toonz/tshapetween.h>
#include <toonz/txshleveltypes.h>
#include <toonz/txsheethandle.h>
#include <toonz/txsheet.h>
#include <toonz/tframehandle.h>
#include <toonz/tobjecthandle.h>
#include <toonz/tcolumnhandle.h>
#include <toonz/dpiscale.h>

// TnzCore includes
#include <tgl.h>
#include <tmetaimage.h>
#include <tstroke.h>
#include <thidelinesegment.h>
#include <tpalette.h>
#include <tcolorstyles.h>
#include <tvectorimage.h>

#include <utility>

namespace {

const double vectorAssistantRadius          = 32.0;
const double vectorAssistantInfluence       = 0.9;
const double vectorAssistantSelectionLength = 3.0;

// Only keep the polyline snapshot. Transform the control points directly so
// that a guide never changes a shared drawing, pose or tween.
void appendGuide(std::vector<VectorAssistants::Guide> &guides,
                 const TStroke &stroke, const TAffine &imageToTrack,
                 const TPointD &start, bool closed) {
  if (stroke.getChunkCount() <= 0 || ArtLayer::hasZeroThickness(stroke)) return;
  auto point = [&](int i) {
    return imageToTrack * convert(stroke.getControlPoint(i));
  };
  VectorAssistants::Guide guide;
  guide.closed = closed;
  guide.add(point(0));
  for (int i = 0; i < stroke.getChunkCount(); ++i) {
    if (!VectorAssistants::appendQuadratic(guide, point(2 * i),
                                           point(2 * i + 1), point(2 * i + 2)))
      return;
  }
  if (!guide.valid()) return;
  if (closed) guide.add(guide.points.front());
  if (VectorAssistants::project(guide, start, 0., guide.totalLength())
          .distance <= vectorAssistantRadius)
    guides.push_back(std::move(guide));
}

void appendVisibleGuides(std::vector<VectorAssistants::Guide> &guides,
                         const TVectorImage &image, const TAffine &imageToTrack,
                         const TPointD &start) {
  TThread::MutexLocker lock(image.getMutex());
  TPalette *palette = image.getPalette();
  if (!palette) return;
  for (UINT i = 0; i < image.getStrokeCount(); ++i) {
    const TStroke *stroke = image.getStroke(i);
    if (!stroke || !stroke->getChunkCount() || stroke->getOpacity() <= 0. ||
        stroke->getStyle() <= 0 ||
        stroke->getStyle() >= palette->getStyleCount())
      continue;
    const TColorStyle *style = palette->getStyle(stroke->getStyle());
    if (!style || !style->isStrokeStyle() ||
        (style->hasMainColor() && !style->getMainColor().m))
      continue;
    const TRectD bounds = imageToTrack * stroke->getCenterlineBBox();
    if (!bounds.enlarge(vectorAssistantRadius).contains(start)) continue;

    // Split at Hidden and Invisible intervals just as the viewer does. A
    // completely transparent span of an opacity envelope is also a gap.
    auto gaps           = image.getHideLineSegments(i);
    const auto &profile = stroke->getOpacityProfile();
    for (size_t j = 1; j < profile.size(); ++j) {
      const auto &a = profile[j - 1], &b = profile[j];
      if (a.y > 0 || b.y > 0 || a.x >= b.x) continue;
      const double length = stroke->getLength();
      gaps.emplace_back(stroke->getParameterAtLength(a.x * length),
                        stroke->getParameterAtLength(b.x * length),
                        THideLineMode::Invisible);
    }
    if (gaps.empty()) {
      appendGuide(guides, *stroke, imageToTrack, start, stroke->isSelfLoop());
    } else {
      for (const auto &range : getVisibleStrokeRanges(gaps))
        appendGuide(guides,
                    extractStrokePortion(*stroke, range.first, range.second),
                    imageToTrack, start, false);
    }
  }
}

std::vector<VectorAssistants::Guide> scanVectorGuides(TTool *tool,
                                                      const TPointD &start) {
  std::vector<VectorAssistants::Guide> guides;
  if (!tool || !tool->getViewer() || !(tool->getToolType() & TTool::LevelTool))
    return guides;
  TApplication *app = tool->getApplication();
  if (!app || !app->getCurrentFrame() ||
      app->getCurrentFrame()->isEditingLevel() || !app->getCurrentObject() ||
      app->getCurrentObject()->isSpline() || !app->getCurrentColumn() ||
      !app->getCurrentXsheet() || !app->getCurrentLevel())
    return guides;
  TXshSimpleLevel *level = app->getCurrentLevel()->getSimpleLevel();
  TXsheet *xsheet        = app->getCurrentXsheet()->getXsheet();
  if (!level || !xsheet ||
      (level->getType() != TZP_XSHLEVEL && level->getType() != OVL_XSHLEVEL &&
       level->getType() != PLI_XSHLEVEL))
    return guides;
  int column  = app->getCurrentColumn()->getColumnIndex();
  TPointD dpi = getCurrentDpiScale(level, tool->getCurrentFid());
  if (column < 0 || !std::isfinite(dpi.x) || !std::isfinite(dpi.y) ||
      dpi.x <= TConsts::epsilon || dpi.y <= TConsts::epsilon ||
      !std::isfinite(tool->getMatrix().det()) ||
      std::abs(tool->getMatrix().det()) <= TConsts::epsilon)
    return guides;
  // Mouse tracks use current-level coordinates: raster pixels or vector units.
  TAffine worldToTrack =
      TScale(1.0 / dpi.x, 1.0 / dpi.y) * tool->getMatrix().inv();
  int frame = app->getCurrentFrame()->getFrame();
  for (int c : {column - 1, column + 1}) {
    if (c < 0 || c >= xsheet->getColumnCount()) continue;
    TXshColumn *reference = xsheet->getColumn(c);
    if (!reference || !reference->isCamstandVisible() ||
        reference->getOpacity() == 0 || reference->isMask())
      continue;
    TXshLevelColumn *levelColumn = reference->getLevelColumn();
    if (!levelColumn) continue;
    // Like Stage, remap the exposure before resolving the shape tween or
    // vector Action. Action playback and the placement use the output row.
    const int sourceRow  = levelColumn->getRemappedRow(frame);
    const TXshCell &cell = levelColumn->getCell(sourceRow);
    auto *sl             = cell.getSimpleLevel();
    if (!sl || sl->getType() != PLI_XSHLEVEL) continue;
    const TAffine imageToTrack = worldToTrack * tool->getColumnMatrix(c);
    if (!std::isfinite(imageToTrack.det()) ||
        std::abs(imageToTrack.det()) <= TConsts::epsilon)
      continue;
    const TVectorImageP image = ShapeTweens::resolveImage(
        levelColumn, sourceRow, frame, cell.getImage(false));
    if (image) appendVisibleGuides(guides, *image, imageToTrack, start);
  }
  return guides;
}

class VectorAssistantInterpolator final : public TTrackInterpolator {
public:
  std::vector<VectorAssistants::Guide> guides;
  std::vector<VectorAssistants::State> states;
  int selected = -1;
  bool decided = false;
  const double influence;

  VectorAssistantInterpolator(TTrack &track,
                              std::vector<VectorAssistants::Guide> guides,
                              double magnetism)
      : TTrackInterpolator(track)
      , guides(std::move(guides))
      , influence(vectorAssistantInfluence * std::min(1.0, magnetism)) {}

  TTrackPoint interpolate(double index) override {
    TTrackPoint p = track.calcPointFromOriginal(index);
    double fraction;
    int i = track.floorIndex(index, &fraction);
    if (!decided || selected < 0 || i < 0 || i >= (int)states.size()) return p;
    if (fraction <= TConsts::epsilon) return track[i];
    // Segmentation can query indices in any order. Never mutate stroke history
    // from an interpolation query, or replay/preview would accumulate drift.
    VectorAssistants::State state = states[i];
    p.position = VectorAssistants::follow(guides[selected], state, p.position,
                                          vectorAssistantRadius, influence);
    return p;
  }

  void update(const TTrack &original) {
    if (original.empty()) {
      track.truncate(0);
      states.clear();
      selected = -1;
      decided  = false;
      original.resetChanges();
      return;
    }
    int start = std::max(0, original.size() - original.pointsAdded);
    if (!decided) {
      if (original.back().length >= vectorAssistantSelectionLength ||
          original.fixedFinished()) {
        int end = 0;
        while (end + 1 < original.size() &&
               original[end].length < vectorAssistantSelectionLength)
          ++end;
        selected = VectorAssistants::chooseGuide(
            guides, original.front().position,
            original[end].position - original.front().position,
            vectorAssistantRadius);
        decided = true;
      }
      // This prefix is still a preview until guide selection is settled.
      start = 0;
    }
    track.truncate(start);
    states.resize(start);
    VectorAssistants::State state =
        start ? states.back() : VectorAssistants::State();
    for (int i = start; i < original.size(); ++i) {
      TTrackPoint p = track.pointFromOriginal(i);
      if (decided && selected >= 0)
        p.position =
            VectorAssistants::follow(guides[selected], state, p.position,
                                     vectorAssistantRadius, influence);
      track.push_back(p, false);
      states.push_back(state);
    }
    if (decided) track.fix_to(original.fixedSize());
    original.resetChanges();
  }

  void draw() const {
    if (selected < 0 || (!states.empty() && states.back().released)) return;
    glPushAttrib(GL_CURRENT_BIT | GL_LINE_BIT | GL_ENABLE_BIT |
                 GL_COLOR_BUFFER_BIT);
    tglColor(TAssistantBase::colorSelect);
    tglEnableLineSmooth(true, 1.0);
    glBegin(GL_LINE_STRIP);
    for (const TPointD &p : guides[selected].points) glVertex2d(p.x, p.y);
    glEnd();
    glPopAttrib();
  }
};

}  // namespace

//*****************************************************************************************
//    TModifierAssistants::Interpolator implementation
//*****************************************************************************************


TTrackPoint
TModifierAssistants::Interpolator::interpolate(double index) {
  TTrackPoint p = track.original ? track.calcPointFromOriginal(index)
                                 : track.interpolateLinear(index);
  return guidelines.empty() ? p : guidelines.front()->smoothTransformPoint(p, magnetism);
}


//*****************************************************************************************
//    TModifierAssistants sources implementation
//*****************************************************************************************


TModifierAssistants::Source::~Source() { }

std::shared_ptr<const TModifierAssistants::ToolSource>
TModifierAssistants::ToolSource::forBrush(TTool *tool, bool assistants,
                                          bool vectorGuides,
                                          TInputModifier::List &replicators) {
  auto result = std::make_shared<ToolSource>(tool);
  // Reuse the brush's replicator scan, including active replicators which
  // contribute no modifiers for this placement.
  if (assistants &&
      !TReplicator::scanReplicators(tool, nullptr, &replicators, false, true,
                                    false, false, nullptr))
    result->m_vectorGuides = vectorGuides;
  return result;
}

bool
TModifierAssistants::ToolSource::scanAssistants(
  const TPointD *positions,
  int positionsCount,
  TGuidelineList *outGuidelines,
  bool draw,
  bool enabledOnly,
  bool markEnabled,
  bool drawGuidelines ) const
{
  return TAssistant::scanAssistants(
    m_tool,
    positions,
    positionsCount,
    outGuidelines,
    draw,
    enabledOnly,
    markEnabled,
    drawGuidelines,
    nullptr );
}


bool
TModifierAssistants::ToolSource::getTrackToScreen(TAffine &trackToScreen) const {
  if (TTool *tool = m_tool)
  if (TToolViewer *viewer = tool->getViewer()) {
    trackToScreen = tool->getMatrix();
    if (tool->getToolType() & TTool::LevelTool)
      if (TObjectHandle *objHandle = TTool::getApplication()->getCurrentObject())
        if (!objHandle->isSpline())
          trackToScreen *= TScale(viewer->getDpiScale().x, viewer->getDpiScale().y);
    trackToScreen *= viewer->get3dViewMatrix().get2d();
    return true;
  }
  return false;
}


bool
TModifierAssistants::FixedSource::scanAssistants(
  const TPointD *positions,
  int positionsCount,
  TGuidelineList *outGuidelines,
  bool,
  bool enabledOnly,
  bool,
  bool ) const
{
  return TAssistant::scanAssistants(
    sources, positions, positionsCount, outGuidelines, enabledOnly );
}


bool
TModifierAssistants::FixedSource::getTrackToScreen(TAffine &outTrackToScreen) const {
  outTrackToScreen = trackToScreen;
  return true;
}


//*****************************************************************************************
//    TModifierAssistants implementation
//*****************************************************************************************


TModifierAssistants::TModifierAssistants(double magnetism):
  magnetism(magnetism),
  sensitiveLength(50.0) { }


bool
TModifierAssistants::scanAssistants(
  const TPointD *positions,
  int positionsCount,
  TGuidelineList *outGuidelines,
  bool draw,
  bool enabledOnly,
  bool drawGuidelines ) const
{
  if (source)
    return source->scanAssistants(
      positions, positionsCount, outGuidelines,
      draw, enabledOnly, magnetism > 0, drawGuidelines );
  if (TInputManager *manager = getManager())
  if (TInputHandler *handler = manager->getHandler())
    return ToolSource(handler->inputGetTool()).scanAssistants(
      positions, positionsCount, outGuidelines,
      draw, enabledOnly, magnetism > 0, drawGuidelines );
  return false;
}


bool
TModifierAssistants::getTrackToScreen(TAffine &trackToScreen) const {
  if (source)
    return source->getTrackToScreen(trackToScreen);
  if (TInputManager *manager = getManager())
  if (TInputHandler *handler = manager->getHandler())
    return ToolSource(handler->inputGetTool()).getTrackToScreen(trackToScreen);
  return false;
}


void
TModifierAssistants::modifyTrack(
  const TTrack &track,
  TTrackList &outTracks )
{
  if (!track.handler) {
    Handler *handler = new Handler();
    track.handler = handler;
    handler->track = new TTrack(track);
    std::vector<VectorAssistants::Guide> guides;
    const auto *brush = dynamic_cast<const ToolSource *>(source.get());
    if (brush && brush->vectorGuideTool() && magnetism > 0.0 &&
        !track.empty() &&
        !scanAssistants(nullptr, 0, nullptr, false, true, false))
      guides =
          scanVectorGuides(brush->vectorGuideTool(), track.front().position);
    if (guides.empty())
      new Interpolator(*handler->track, magnetism);
    else
      new VectorAssistantInterpolator(*handler->track, std::move(guides),
                                      magnetism);
  }
  
  Handler *handler = dynamic_cast<Handler*>(track.handler.getPointer());
  if (!handler)
    return;
  
  outTracks.push_back(handler->track);
  TTrack &subTrack = *handler->track;
  if (auto *vector = dynamic_cast<VectorAssistantInterpolator *>(
          subTrack.getInterpolator().getPointer())) {
    if (track.changed()) vector->update(track);
    return;
  }
  Interpolator *intr = dynamic_cast<Interpolator*>(subTrack.getInterpolator().getPointer());
  if (!intr)
    return;
  
  if (!track.changed())
    return;
  
  // remove points
  int start = track.size() - track.pointsAdded;
  if (start < 0) start = 0;

  if (intr->magnetism && start <= 0) {
    intr->guidelines.clear();
    scanAssistants(&track[0].position, 1, &intr->guidelines, false, true, false);
  }
  
  bool fixed = subTrack.fixedSize() || intr->guidelines.size() <= 1;

  // select guideline
  TAffine trackToScreen;
  if (!fixed)
  if (getTrackToScreen(trackToScreen)) {
    TGuidelineP guideline = TGuideline::findBest(intr->guidelines, track, trackToScreen, fixed);
    if (guideline != intr->guidelines.front())
      for(int i = 1; i < (int)intr->guidelines.size(); ++i)
        if (intr->guidelines[i] == guideline) {
          std::swap(intr->guidelines[i], intr->guidelines.front());
          start = 0;
          break;
        }
  }

  // add points
  subTrack.truncate(start);
  for(int i = start; i < track.size(); ++i)
    subTrack.push_back( intr->interpolate(i), false );
  
  // fix points
  if (fixed || track.fixedFinished())
    subTrack.fix_to(track.fixedSize());

  track.resetChanges();
}

TRectD TModifierAssistants::calcDrawBounds(const TTrackList &tracks,
                                           const THoverList &) {
  for (const TTrackP &track : tracks)
    if (Handler *handler = dynamic_cast<Handler *>(track->handler.getPointer()))
      if (dynamic_cast<VectorAssistantInterpolator *>(
              handler->track->getInterpolator().getPointer()))
        return TConsts::infiniteRectD;
  if (scanAssistants(NULL, 0, NULL, false, false, false))
    return TConsts::infiniteRectD;
  return TRectD();
}

void
TModifierAssistants::drawTrack(const TTrack &track) {
  Handler *handler = dynamic_cast<Handler*>(track.handler.getPointer());
  if (!handler) return;
  
  TTrack &subTrack = *handler->track;
  if (auto *vector = dynamic_cast<VectorAssistantInterpolator *>(
          subTrack.getInterpolator().getPointer())) {
    vector->draw();
    return;
  }
  Interpolator *intr = dynamic_cast<Interpolator*>(subTrack.getInterpolator().getPointer());
  if (!intr) return;
  
  const TGuidelineList &guidelines = intr->guidelines;
  if (guidelines.empty())
    return;
  
  guidelines.front()->draw(true);
  for(TGuidelineList::const_iterator i = guidelines.begin() + 1; i != guidelines.end(); ++i)
    (*i)->draw();
}


void
TModifierAssistants::draw(const TTrackList &tracks, const THoverList &hovers) {
  THoverList allHovers;
  allHovers.reserve(hovers.size() + tracks.size());
  if (tracks.empty()) // hide hovers if track exists
    allHovers.insert(allHovers.end(), hovers.begin(), hovers.end());
  for(TTrackList::const_iterator i = tracks.begin(); i != tracks.end(); ++i)
    if (Handler *handler = dynamic_cast<Handler*>((*i)->handler.getPointer()))
      allHovers.push_back( handler->track->back().position );
  
  // draw assistants and guidelines
  scanAssistants(
    allHovers.empty() ? NULL : &allHovers.front(),
    (int)allHovers.size(),
    nullptr,
    true,
    false,
    true );

  // draw tracks
  TInputModifier::drawTracks(tracks);
}
