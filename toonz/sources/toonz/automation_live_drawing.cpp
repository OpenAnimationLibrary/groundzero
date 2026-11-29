// The live drawing domain (contract w5-live-drawing). Every write runs the
// detached tool's own handler on a private copy of the target drawing and
// palette (D-LD-2, D-LD-3), so every refusal and every result is the detached
// tool's; only then, after the freshness check, the result enters the live
// level as one DrawingUndo (D-LD-4, R-U2 shape (a)).

#include "automation_live_drawing.h"

#include "automation_brush.h"
#include "automation_drawing_common.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"
#include "automation_live_protocol.h"
#include "automation_vector_groups.h"

#include "tapp.h"
#include "tcolorstyles.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/tcamera.h"
#include "toonz/autoclose.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/palettecontroller.h"
#include "toonz/toonzscene.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/icongenerator.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QWidget>

#include <algorithm>
#include <atomic>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace GroundzeroAutomation {
namespace Live {
namespace {

// What a live drawing write puts back: a whole vector drawing, the changed
// rectangle of a raster drawing, or one palette style.
enum class Kind { Vector, Raster, Palette };

struct DrawingTool final {
  const char* name;
  const char* detached;
  Kind kind;
  bool brush;
  const char* label;
  const char* description;
};

const std::vector<DrawingTool>& tools() {
  static const std::vector<DrawingTool> result{
      {"live.brush.stroke", "brush.stroke", Kind::Vector, true, "Brush stroke",
       "Paint one vector brush gesture in the open editor as one undo step, "
       "with brush.stroke's input and rules on a live level handle: no "
       "assistance, no paint_selection. Edit mode only."},
      {"live.vector.fill", "vector.fill", Kind::Vector, false, "Fill",
       "Fill vector regions in the open editor as one undo step, with "
       "vector.fill's input and rules on a live level handle: points and "
       "areas, no region handles. Edit mode only."},
      {"live.raster.patch", "raster.patch", Kind::Raster, false, "Raster patch",
       "Write a rectangle of raster pixels in the open editor as one undo "
       "step, with raster.patch's input and rules on a live level handle; the "
       "undo keeps the changed tile. Edit mode only."},
      {"live.palette.update_style", "palette.update_style", Kind::Palette,
       false, "Style colour",
       "Edit a solid palette style in the open editor as one undo step, with "
       "palette.update_style's input and rules on a live level handle: a "
       "locked palette and a linked style are refused, an animated style "
       "needs its keyframe. Edit mode only."},
      {"live.vector.group.create", "vector.group.create", Kind::Vector, false,
       "Group",
       "Group whole children of a container in the open editor as one undo "
       "step, with vector.group.create's input and rules (parent_depth for "
       "nested groups); the person's entered group and stroke selection are "
       "kept by stroke identity. Edit mode only."},
      {"live.vector.group.remove", "vector.group.remove", Kind::Vector, false,
       "Ungroup",
       "Remove one group in the open editor as one undo step, with "
       "vector.group.remove's input and rules (parent_depth for nested "
       "groups); the person's entered group and stroke selection are kept by "
       "stroke identity. Edit mode only."},
      {"live.vector.order.move", "vector.order.move", Kind::Vector, false,
       "Move strokes",
       "Move one child of a container in the stacking order in the open "
       "editor as one undo step, with vector.order.move's input and rules; "
       "the person's entered group and stroke selection are kept by stroke "
       "identity. Edit mode only."}};
  return result;
}

const DrawingTool* findTool(const QString& method) {
  for (const DrawingTool& tool : tools())
    if (method == tool.name) return &tool;
  return nullptr;
}

// ------------------------------------------------------------- descriptors

QJsonObject detachedDescriptor(const QString& name) {
  for (const QJsonArray& catalog :
       {GroundzeroAutomation::drawingOperations(), vectorToolsetOperations(),
        rasterToolsetOperations(), brushOperations()})
    for (const QJsonValue& entry : catalog)
      if (entry.toObject().value("name") == name) return entry.toObject();
  return {};
}

QJsonObject withMaximum(QJsonObject arraySchema, int maximum) {
  arraySchema.insert("maxItems", maximum);
  return arraySchema;
}

// D-LD-7: the brush without paint_selection and its selection handle, and
// assistance off only.
void narrowBrush(QJsonObject& properties) {
  QJsonObject brush  = properties.value("brush").toObject();
  QJsonObject fields = brush.value("properties").toObject();
  fields.remove("selection_id");
  QJsonObject mode = fields.value("paint_mode").toObject();
  QJsonArray modes;
  for (const QJsonValue& value : mode.value("enum").toArray())
    if (value != "paint_selection") modes.append(value);
  mode.insert("enum", modes);
  fields.insert("paint_mode", mode);
  brush.insert("properties", fields);
  properties.insert("brush", brush);
  properties.insert(
      "assistance",
      QJsonObject{
          {"type", "object"},
          {"properties",
           QJsonObject{{"mode", QJsonObject{{"type", "string"},
                                            {"enum", QJsonArray{"off"}}}}}},
          {"required", QJsonArray{"mode"}},
          {"additionalProperties", false}});
  properties.insert(
      "samples",
      withMaximum(properties.value("samples").toObject(), MaxLiveSamples));
}

// D-LD-7: points and areas only, at most MaxLiveFillTargets.
void narrowFill(QJsonObject& properties) {
  QJsonObject targets = properties.value("targets").toObject();
  QJsonObject items   = targets.value("items").toObject();
  QJsonObject fields  = items.value("properties").toObject();
  fields.remove("region_id");
  items.insert("properties", fields);
  targets.insert("items", items);
  properties.insert("targets", withMaximum(targets, MaxLiveFillTargets));
}

QJsonObject liveDescriptor(const DrawingTool& tool) {
  const QJsonObject detached = detachedDescriptor(tool.detached);
  if (detached.isEmpty())
    throw Error("native_error",
                QString("The detached tool %1 is not in this build.")
                    .arg(tool.detached));
  const QJsonObject schema = detached.value("inputSchema").toObject();
  QJsonObject properties   = schema.value("properties").toObject();
  properties.remove("document_id");
  properties.remove("expected_revision");
  if (QLatin1String(tool.detached) == QLatin1String("brush.stroke"))
    narrowBrush(properties);
  if (QLatin1String(tool.detached) == QLatin1String("vector.fill"))
    narrowFill(properties);
  if (QLatin1String(tool.detached) == QLatin1String("raster.patch"))
    properties.insert(
        "pixels",
        withMaximum(properties.value("pixels").toObject(), MaxLivePatchPixels));
  QJsonArray required;
  for (const QJsonValue& name : schema.value("required").toArray())
    if (name != "document_id" && name != "expected_revision")
      required.append(name);
  const QJsonObject common = liveWriteProperties();
  for (auto it = common.constBegin(); it != common.constEnd(); ++it) {
    properties.insert(it.key(), it.value());
    if (!required.contains(it.key())) required.append(it.key());
  }
  return {{"name", tool.name},
          {"description", tool.description},
          {"inputSchema", QJsonObject{{"type", "object"},
                                      {"properties", properties},
                                      {"required", required},
                                      {"additionalProperties", false}}},
          {"annotations", QJsonObject{{"readOnlyHint", false},
                                      {"destructiveHint", false},
                                      {"idempotentHint", true},
                                      {"openWorldHint", false}}}};
}

// ---------------------------------------------------------- private copy

// D-LD-3: one scratch context for the process, in a private folder; it never
// writes a project file or makes a project current.
Context& scratchContext() {
  static QTemporaryDir folder(QDir::tempPath() + "/gz-live-drawing-XXXXXX");
  if (!folder.isValid())
    throw Error("io_error",
                "Cannot create the live drawing domain's private folder.");
  static Context context(Context::Scratch{}, folder.path());
  return context;
}

// The private copy of the target drawing, on the GUI thread. A vector
// drawing is copied with its fill data but without computing its regions
// (AM-LD-1-6: computing them is most of a clone's cost); compute() finds them
// on the worker thread from that data, as a full clone would. The person's
// entered group is entered again toward the same stroke.
TImageP cloneDrawing(const TImageP& image, TPalette* palette) {
  if (const TVectorImageP vector = image) {
    TVectorImageP copy = vector->cloneWithoutRegions();
    const int depth    = vector->isInsideGroup();
    for (UINT index = 0; depth > 0 && index < vector->getStrokeCount();
         ++index) {
      if (!vector->isEnteredGroupStroke(int(index))) continue;
      while (copy->isInsideGroup() < depth && copy->enterGroup(int(index))) {
      }
      break;
    }
    copy->setPalette(palette);
    return TImageP(copy.getPointer());
  }
  return TImageP(image->cloneImage());
}

// D-LD-2: a private scene holding a copy of the live level with only the
// target drawing (none for a palette edit) and a copy of its palette, in a
// document of the scratch context; removed with this object.
class PrivateCopy final {
public:
  PrivateCopy(ToonzScene& scene, TXshSimpleLevel& live, const TFrameId* frame)
      : m_context(scratchContext()) {
    m_context.resetMutationStarted();
    auto copy = std::make_unique<ToonzScene>();
    // The camera's size and resolution give the brush its DPI (cameraDpi).
    TCamera* camera = copy->getCurrentCamera();
    camera->setSize(scene.getCurrentCamera()->getSize());
    camera->setRes(scene.getCurrentCamera()->getRes());
    m_document  = &m_context.addDocument(std::move(copy));
    auto* level = new TXshSimpleLevel(live.getName());
    level->setScene(m_document->scene.get());
    level->setType(live.getType());
    *level->getProperties() = *live.getProperties();
    if (TPalette* palette = live.getPalette()) {
      TPalette* clone = palette->clone();
      clone->setIsLocked(palette->isLocked());
      clone->setFrame(palette->getFrame());
      level->setPalette(clone);
    }
    if (frame)
      level->setFrame(*frame, cloneDrawing(live.getFrame(*frame, false),
                                           level->getPalette()));
    m_document->scene->getLevelSet()->insertLevel(level);
    m_level   = level;
    m_levelId = m_document->idForLevel(level);
    if (frame) m_original = level->getFrame(*frame, false);
  }
  ~PrivateCopy() { m_context.removeDocument(m_document->id); }
  PrivateCopy(const PrivateCopy&)            = delete;
  PrivateCopy& operator=(const PrivateCopy&) = delete;

  TXshSimpleLevel* level() const { return m_level; }
  const QString& levelId() const { return m_levelId; }
  // The drawing object the copy started with, held so it outlives a detached
  // tool's publication; a tool that changes the drawing publishes another.
  const TImageP& original() const { return m_original; }

  // The detached handler, on the private document with the caller's input.
  QJsonObject run(const DrawingTool& tool, QJsonObject params) {
    for (const char* name :
         {"instance_id", "scene_epoch", "expected_fingerprint"})
      params.remove(name);
    params.insert("document_id", m_document->id);
    params.insert("expected_revision", m_document->revisionText());
    params.insert("level_id", m_levelId);
    const QString method(tool.detached);
    return (tool.brush ? executeBrush(m_context, method, params)
                       : executeDrawing(m_context, method, params))
        .toObject();
  }

private:
  Context& m_context;
  Document* m_document     = nullptr;
  TXshSimpleLevel* m_level = nullptr;
  QString m_levelId;
  TImageP m_original;
};

// The private level handle in a detached result or error, put back as the
// live one.
QJsonValue liveHandles(const QJsonValue& value, const QString& privateId,
                       const QString& liveId) {
  if (value.isString())
    return value.toString() == privateId ? QJsonValue(liveId) : value;
  if (value.isArray()) {
    QJsonArray result;
    for (const QJsonValue& item : value.toArray())
      result.append(liveHandles(item, privateId, liveId));
    return result;
  }
  if (!value.isObject()) return value;
  QJsonObject result = value.toObject();
  for (auto it = result.begin(); it != result.end(); ++it)
    it.value() = liveHandles(it.value(), privateId, liveId);
  return result;
}

// ------------------------------------------------------- admission (live)

[[noreturn]] void overLimit(const char* limit, int maximum,
                            const QString& message) {
  throw Error("resource_limit", message,
              {{"limit", limit}, {"maximum", maximum}});
}

void requireVectorLimits(const TVectorImage& image) {
  if (int(image.getStrokeCount()) > MaxLiveVectorStrokes)
    overLimit(
        "vector_strokes", MaxLiveVectorStrokes,
        QString("Live drawing writes take drawings of at most %1 strokes; "
                "use the detached tool for larger ones.")
            .arg(MaxLiveVectorStrokes));
  int points = 0;
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    points += image.getStroke(index)->getControlPointCount();
  if (points > MaxLiveVectorPoints)
    overLimit("vector_points", MaxLiveVectorPoints,
              QString("Live drawing writes take drawings of at most %1 control "
                      "points; use the detached tool for larger ones.")
                  .arg(MaxLiveVectorPoints));
}

void requireRasterLimits(const TImageP& image) {
  const TRasterP raster = image->raster();
  if (raster && qint64(raster->getLx()) * raster->getLy() > MaxLiveRasterPixels)
    overLimit("raster_pixels", MaxLiveRasterPixels,
              QString("Live raster writes take drawings of at most %1 pixels; "
                      "use the detached tool for larger ones.")
                  .arg(MaxLiveRasterPixels));
}

TXshSimpleLevel* liveLevel(SceneState& state, const QString& id) {
  TXshSimpleLevel* level = resolveLevel(state, id)->getSimpleLevel();
  const int type         = level ? level->getType() : NO_XSHLEVEL;
  if (type != PLI_XSHLEVEL && type != TZP_XSHLEVEL && type != OVL_XSHLEVEL)
    throw Error("unsupported_type",
                "Live drawing writes take vector, Toonz raster and RGBA "
                "levels.",
                {{"level_id", id}});
  return level;
}

// The editor never draws on a read-only level or drawing; neither does a
// live write (the reasons of the detached vector tools).
void requireWritableDrawing(TXshSimpleLevel* level, const TFrameId& frame,
                            const QString& id) {
  const char* reason = nullptr;
  if (level->isReadOnly())
    reason = "level_read_only";
  else if (level->isFrameReadOnly(frame))
    reason = "frame_read_only";
  if (reason)
    throw Error("locked", "The drawing is read-only; nothing changed.",
                {{"level_id", id},
                 {"drawing_id", DrawingCommon::frameJson(frame)},
                 {"reason", reason}});
}

TImageP liveDrawing(TXshSimpleLevel* level, const TFrameId& frame) {
  if (!level->isFid(frame))
    throw Error("not_found", "Drawing identity does not exist");
  const TImageP image = level->getFrame(frame, false);
  if (!image)
    throw Error("asset_unavailable", "The native drawing could not be loaded");
  return image;
}

// --------------------------------------------------------------- the undo

// A palette style with its keys, deep enough that a later edit of the live
// palette never reaches it.
struct StyleState final {
  std::unique_ptr<TColorStyle> style;
  TPalette::StyleAnimation keys;
  bool edited = false;
};

StyleState styleState(const TPalette& palette, int id) {
  StyleState state;
  state.style.reset(palette.getStyle(id)->clone());
  state.edited = palette.getStyle(id)->getIsEditedFlag();
  for (const auto& key : palette.getStyleAnimation(id))
    state.keys.emplace(
        key.first, TPalette::StyleKey{TColorStyleP(key.second.style->clone()),
                                      key.second.interpolation});
  return state;
}

// The record a palette style edit is compared and reported by.
QJsonObject styleRecord(const TPalette& palette, int id) {
  const TColorStyle* style = palette.getStyle(id);
  const auto colour        = [](const TPixel32& c) {
    return QJsonArray{int(c.r), int(c.g), int(c.b), int(c.m)};
  };
  QJsonArray keys;
  for (const auto& key : palette.getStyleAnimation(id))
    keys.append(QJsonArray{key.first, colour(key.second.style->getMainColor()),
                           static_cast<int>(key.second.interpolation.timing),
                           static_cast<int>(key.second.interpolation.space)});
  return {{"style_id", id},
          {"color", colour(style->getMainColor())},
          {"edited", style->getIsEditedFlag()},
          {"keys", keys}};
}

// R-C4, D-LD-5: what the editor fires after a drawing command
// (TTool::notifyImageChanged), only while the scene is the current one.
void notifyDrawingChanged(const ToonzScene* scene, TXshSimpleLevel* level,
                          const TFrameId& frame, bool palette) {
  TApp* app = TApp::instance();
  if (app->getCurrentScene()->getScene() != scene) return;
  app->getCurrentScene()->setDirtyFlag(true);
  if (!palette) {
    IconGenerator::instance()->invalidate(level, frame);
    if (level->getType() & RASTER_TYPE)
      TAutocloser::invalidateSegmentCache(level->getImageId(frame, 0));
  }
  IconGenerator::instance()->invalidateSceneIcon();
  if (palette) {
    TPaletteHandle* handle =
        app->getPaletteController()->getCurrentLevelPalette();
    handle->notifyColorStyleChanged(false);
    handle->notifyPaletteChanged();
  }
  notifyLevelChanged(scene);
  app->getCurrentXsheet()->notifyXsheetChanged();
}

// D-LD-4: one live drawing step. Undo and redo read no live state.
class DrawingUndo final : public LiveUndo {
public:
  DrawingUndo(const QString& label, std::shared_ptr<void> lease,
              const ToonzScene* scene, TXshSimpleLevel* level,
              const TFrameId& frame)
      : LiveUndo("drawing", label, std::move(lease))
      , m_scene(scene)
      , m_level(level)
      , m_frame(frame) {}

  // `before` is the drawing the live level leaves and `after` a snapshot of
  // the result, both out of every level; the first put(true) puts `first`,
  // the result itself, so the commit clones nothing (AM-LD-1-6); every
  // later undo and redo puts a clone.
  void setVector(const TVectorImageP& before, const TVectorImageP& after,
                 const TVectorImageP& first) {
    m_kind         = Kind::Vector;
    m_vectorBefore = before;
    m_vectorAfter  = after;
    m_first        = first;
  }
  // The changed rectangle's pixels before and after, and both saveboxes.
  void setRaster(const TRect& rect, const TRasterP& before,
                 const TRasterP& after, const TRect& saveboxBefore,
                 const TRect& saveboxAfter) {
    m_kind          = Kind::Raster;
    m_rect          = rect;
    m_rasterBefore  = before;
    m_rasterAfter   = after;
    m_saveboxBefore = saveboxBefore;
    m_saveboxAfter  = saveboxAfter;
  }
  void setStyle(int id, StyleState before, StyleState after) {
    m_kind        = Kind::Palette;
    m_styleId     = id;
    m_styleBefore = std::move(before);
    m_styleAfter  = std::move(after);
  }

  void undo() const override { put(false); }
  void redo() const override { put(true); }
  int getSize() const override {
    qint64 bytes = sizeof(*this);
    for (const TVectorImageP& image : {m_vectorBefore, m_vectorAfter})
      if (image)
        for (UINT index = 0; index < image->getStrokeCount(); ++index)
          bytes +=
              64 + qint64(image->getStroke(index)->getControlPointCount()) *
                       sizeof(TThickPoint);
    for (const TRasterP& tile : {m_rasterBefore, m_rasterAfter})
      if (tile)
        bytes += qint64(tile->getLx()) * tile->getLy() * tile->getPixelSize();
    return int(std::min<qint64>(bytes, std::numeric_limits<int>::max()));
  }

  // The live drawing after put(true), for the runner's verification.
  void put(bool after) const {
    switch (m_kind) {
    case Kind::Vector: {
      TVectorImageP image = after && m_first
                                ? m_first
                                : (after ? m_vectorAfter : m_vectorBefore)
                                      ->cloneWithGroupContext();
      m_first             = TVectorImageP();
      image->setPalette(m_level->getPalette());
      m_level->setFrame(m_frame, TImageP(image.getPointer()));
      break;
    }
    case Kind::Raster: {
      const TImageP image = m_level->getFrame(m_frame, true);
      TRasterP raster     = image->raster();
      raster->lock();
      raster->copy(after ? m_rasterAfter : m_rasterBefore, m_rect.getP00());
      raster->unlock();
      setSavebox(image, after ? m_saveboxAfter : m_saveboxBefore);
      m_level->touchFrame(m_frame);
      break;
    }
    case Kind::Palette: {
      TPalette* palette       = m_level->getPalette();
      const StyleState& state = after ? m_styleAfter : m_styleBefore;
      palette->replaceStyleAnimation(m_styleId, state.keys, *state.style);
      palette->getStyle(m_styleId)->setIsEditedFlag(state.edited);
      palette->getStyle(m_styleId)->invalidateIcon();
      palette->setDirtyFlag(true);
      break;
    }
    }
    m_level->setDirtyFlag(true);
    notifyDrawingChanged(m_scene, m_level.getPointer(), m_frame,
                         m_kind == Kind::Palette);
  }

  static TRect savebox(const TImageP& image) {
    if (const TToonzImageP toonz = image) return toonz->getSavebox();
    if (const TRasterImageP raster = image) return raster->getSavebox();
    return TRect();
  }
  static void setSavebox(const TImageP& image, const TRect& box) {
    if (const TToonzImageP toonz = image) toonz->setSavebox(box);
    if (const TRasterImageP raster = image) raster->setSavebox(box);
  }

private:
  const ToonzScene* m_scene;
  TXshSimpleLevelP m_level;
  TFrameId m_frame;
  Kind m_kind = Kind::Vector;
  TVectorImageP m_vectorBefore, m_vectorAfter;
  mutable TVectorImageP m_first;
  TRect m_rect;
  TRasterP m_rasterBefore, m_rasterAfter;
  TRect m_saveboxBefore, m_saveboxAfter;
  int m_styleId = 0;
  StyleState m_styleBefore, m_styleAfter;
};

// The smallest rectangle holding every pixel that differs, or an empty one.
TRect changedRect(const TRasterP& before, const TRasterP& after) {
  if (before->getSize() != after->getSize() ||
      before->getPixelSize() != after->getPixelSize())
    throw Error("native_error",
                "The detached raster result changed the drawing's size.");
  const int width = before->getLx(), bytes = width * before->getPixelSize();
  int x0 = width, y0 = before->getLy(), x1 = -1, y1 = -1;
  before->lock();
  after->lock();
  for (int y = 0; y < before->getLy(); ++y) {
    const UCHAR* a = before->getRawData(0, y);
    const UCHAR* b = after->getRawData(0, y);
    if (std::equal(a, a + bytes, b)) continue;
    y0 = std::min(y0, y);
    y1 = y;
    for (int x = 0; x < width; ++x)
      if (!std::equal(a + x * before->getPixelSize(),
                      a + (x + 1) * before->getPixelSize(),
                      b + x * before->getPixelSize())) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
      }
  }
  after->unlock();
  before->unlock();
  return x1 < 0 ? TRect() : TRect(x0, y0, x1, y1);
}

// --------------------------------------------------------------- results

constexpr int ReceiptBudget = 3584;

int compactSize(const QJsonObject& value) {
  return QJsonDocument(value).toJson(QJsonDocument::Compact).size();
}

// R-T3: a receipt holds deltas. The largest arrays of the detached result
// give way, largest first, to {omitted, count, sha256} until it fits.
void fitReceipt(QJsonObject& result, int budget = ReceiptBudget) {
  while (compactSize(result) > budget) {
    QString largest;
    int size = 0;
    for (auto it = result.constBegin(); it != result.constEnd(); ++it) {
      if (!it.value().isArray() && !it.value().isObject()) continue;
      const QByteArray bytes = it.value().isArray()
                                   ? QJsonDocument(it.value().toArray())
                                         .toJson(QJsonDocument::Compact)
                                   : QJsonDocument(it.value().toObject())
                                         .toJson(QJsonDocument::Compact);
      if (bytes.size() > size) {
        size    = bytes.size();
        largest = it.key();
      }
    }
    if (largest.isEmpty() || size < 64)
      throw Error("native_error",
                  "The live drawing result does not fit its receipt.");
    const QJsonValue value = result.value(largest);
    const QByteArray bytes =
        value.isArray()
            ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)
            : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
    result.insert(
        largest,
        QJsonObject{{"omitted", true},
                    {"count", value.isArray() ? value.toArray().size()
                                              : value.toObject().size()},
                    {"sha256",
                     QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex())}});
  }
}

// ----------------------------------------------------------------- runner

struct Target final {
  QString levelId;
  TXshSimpleLevel* level = nullptr;
  bool hasFrame          = false;
  TFrameId frame;
  TImageP image;
};

Target admit(SceneState& state, const DrawingTool& tool,
             const QJsonObject& params) {
  requireWritable(state, params);
  const QStringList busy = drawingBusyReasons();
  if (!busy.isEmpty())
    throw Error("gui_busy",
                "The person holds the mouse in an editor widget; live drawing "
                "writes wait until the gesture ends.",
                {{"reasons", QJsonArray::fromStringList(busy)}});
  Target target;
  target.levelId = requiredString(params, "level_id");
  target.level   = liveLevel(state, target.levelId);
  if (tool.kind == Kind::Palette) {
    if (target.level->isReadOnly())
      throw Error(
          "locked", "The level is read-only; nothing changed.",
          {{"level_id", target.levelId}, {"reason", "level_read_only"}});
    return target;
  }
  target.hasFrame = true;
  target.frame    = DrawingCommon::frameId(params);
  target.image    = liveDrawing(target.level, target.frame);
  requireWritableDrawing(target.level, target.frame, target.levelId);
  if (const TVectorImageP vector = target.image)
    requireVectorLimits(*vector);
  else
    requireRasterLimits(target.image);
  return target;
}

// The detached handler on the private copy; its refusals are the live ones.
QJsonObject runDetached(PrivateCopy& copy, const DrawingTool& tool,
                        const Target& target, const QJsonObject& params) {
  try {
    return liveHandles(copy.run(tool, params), copy.levelId(), target.levelId)
        .toObject();
  } catch (const Error& error) {
    throw Error(
        error.code, error.message,
        liveHandles(error.details, copy.levelId(), target.levelId).toObject());
  }
}

std::vector<int> strokeIds(const TVectorImage& image) {
  std::vector<int> ids;
  ids.reserve(image.getStrokeCount());
  for (UINT index = 0; index < image.getStrokeCount(); ++index)
    ids.push_back(image.getStroke(index)->getId());
  return ids;
}

bool sameTile(const TRasterP& raster, TRect rect, const TRasterP& tile) {
  const TRasterP area = raster->extract(rect);
  if (!area || area->getSize() != tile->getSize()) return false;
  const int bytes = tile->getLx() * tile->getPixelSize();
  bool same       = true;
  area->lock();
  tile->lock();
  for (int y = 0; y < tile->getLy() && same; ++y)
    same = std::equal(area->getRawData(0, y), area->getRawData(0, y) + bytes,
                      tile->getRawData(0, y));
  tile->unlock();
  area->unlock();
  return same;
}

TRasterP tileOf(const TRasterP& raster, TRect rect) {
  return raster->extract(rect)->clone();
}

// One private copy at a time: the scratch context and its document serve one
// write, from its admission to its end, whatever thread ends it.
std::atomic<bool> scratchInUse{false};

class ScratchClaim final {
public:
  ScratchClaim() {
    bool expected = false;
    if (!scratchInUse.compare_exchange_strong(expected, true))
      throw Error("gui_busy",
                  "Another live drawing write is still computing; retry when "
                  "it has ended.",
                  {{"reasons", QJsonArray{"drawing_compute"}}});
  }
  ~ScratchClaim() { scratchInUse = false; }
  ScratchClaim(const ScratchClaim&)            = delete;
  ScratchClaim& operator=(const ScratchClaim&) = delete;
};

// AM-LD-1-6: a live drawing write in three steps. begin (GUI thread):
// admission, freshness and the private copy. compute (a worker thread): the
// detached handler on the copy, and everything that reads only the copy.
// finish (GUI thread): the freshness check again (a person's edit meanwhile
// is stale_target, nothing changes), then the one DrawingUndo.
class DrawingJob final : public DomainJob {
public:
  DrawingJob(SceneState& state, const DrawingTool& tool,
             const QJsonObject& params)
      : m_tool(tool), m_params(params) {
    m_target = admit(state, tool, params);
    m_held   = m_target.level;
    requireDocumentFresh(state, params);
    m_copy = std::make_unique<PrivateCopy>(
        *sceneOf(state), *m_target.level,
        m_target.hasFrame ? &m_target.frame : nullptr);
  }

  void compute() noexcept override {
    try {
      if (const TVectorImageP vector = m_copy->original())
        vector->findRegions();
      m_result = runDetached(*m_copy, m_tool, m_target, m_params);
      // The detached result's long lists (a group tree, an order mapping of
      // every stroke) are cut here, off the GUI thread, leaving room for the
      // fields finish() adds.
      fitReceipt(m_result, ReceiptBudget - 1024);
      if (m_tool.kind != Kind::Palette) settle();
    } catch (...) {
      m_failure = std::current_exception();
    }
  }

  QJsonObject finish(SceneState& state) override {
    requireWritable(state, m_params);
    const QStringList busy = drawingBusyReasons();
    if (!busy.isEmpty())
      throw Error("gui_busy",
                  "The person holds the mouse in an editor widget; the live "
                  "drawing write changed nothing.",
                  {{"reasons", QJsonArray::fromStringList(busy)}});
    requireDocumentFresh(state, m_params);
    if (m_failure) std::rethrow_exception(m_failure);
    const CommitLabel label{
        "drawing", m_params.value("operation_id").toString(), m_tool.label};
    std::unique_ptr<DrawingUndo> undo = makeUndo(state, label);
    QJsonObject result                = m_result;
    const std::vector<int> selected =
        m_tool.kind == Kind::Vector
            ? selectedStrokeIds(TVectorImageP(m_target.image).getPointer())
            : std::vector<int>();
    QJsonValue followed;
    if (!undo) {
      result.insert("history", unchangedHistory(state));
    } else {
      DrawingUndo* entry = undo.get();
      result.insert("history", commitUndo(state, label, [&]() {
                      changeOrRestore(state, *entry, [&]() {
                        entry->put(true);
                        if (m_tool.kind == Kind::Vector)
                          followed = followStrokeSelection(m_after.getPointer(),
                                                           selected);
                      });
                      return std::unique_ptr<LiveUndo>(undo.release());
                    }));
      verifyCommitted();
      // D-LD-10: a drawing write changes no section of the snapshot.
      ScopeCheck::verifyAfter(state, EditScope{});
    }
    if (m_tool.kind == Kind::Vector)
      result.insert("selection_followed", followed);
    result.insert("level_id", m_target.levelId);
    result.insert("changed", m_changed);
    result.insert("undo_entry_added", m_changed);
    result.insert("before_fingerprint", m_params.value("expected_fingerprint"));
    result.insert("after_fingerprint", documentFingerprint(state));
    result.insert("observation_serial",
                  refreshScene(state).value("observation_serial"));
    fitReceipt(result);
    return result;
  }

private:
  // Worker thread, the copy only. The detached tools publish a new drawing
  // object when, and only when, they change the drawing.
  void settle() {
    const TImageP after = m_copy->level()->getFrame(m_target.frame, false);
    m_published         = after.getPointer() != m_copy->original().getPointer();
    if (!m_published) return;
    const TImageP& original = m_copy->original();
    if (m_tool.kind == Kind::Vector) {
      m_after = after;
      requireVectorLimits(*m_after);
      // The drawing the editor shows next has its regions already: no
      // viewer computes them on the GUI thread after the commit.
      m_after->findRegions();
      const TVectorImageP source = original;
      DrawingCommon::restoreEnteredContext(
          m_after, DrawingCommon::enteredContext(
                       source, DrawingCommon::groupStructure(source)));
      m_snapshot = m_after->cloneWithGroupContext();
      m_strokes  = strokeIds(*m_after);
      return;
    }
    m_rect = changedRect(original->raster(), after->raster());
    if (m_rect.isEmpty()) return;
    m_tileBefore    = tileOf(original->raster(), m_rect);
    m_tileAfter     = tileOf(after->raster(), m_rect);
    m_saveboxBefore = DrawingUndo::savebox(original);
    m_saveboxAfter  = DrawingUndo::savebox(after);
  }

  // GUI thread: the undo that applies the result, or null for no change.
  std::unique_ptr<DrawingUndo> makeUndo(SceneState& state,
                                        const CommitLabel& label) {
    auto undo = std::make_unique<DrawingUndo>(label.label, sceneLease(state),
                                              sceneOf(state), m_target.level,
                                              m_target.frame);
    if (m_tool.kind == Kind::Palette) {
      const int id = m_params.value("style_id").toInt();
      m_style      = styleRecord(*m_copy->level()->getPalette(), id);
      m_changed    = m_style != styleRecord(*m_target.level->getPalette(), id);
      undo->setStyle(id, styleState(*m_target.level->getPalette(), id),
                     styleState(*m_copy->level()->getPalette(), id));
    } else if (m_tool.kind == Kind::Vector) {
      m_changed = m_published;
      if (m_changed) undo->setVector(m_target.image, m_snapshot, m_after);
    } else {
      m_changed = m_published && !m_rect.isEmpty();
      if (m_changed)
        undo->setRaster(m_rect, m_tileBefore, m_tileAfter, m_saveboxBefore,
                        m_saveboxAfter);
    }
    // A detached no-change result stays one, even where the private copy's
    // canonical round trip would differ from a drawing never saved (R-U4).
    if (m_params.value("dry_run").toBool(false) ||
        !m_result.value("changed").toBool(true))
      m_changed = false;
    return m_changed ? std::move(undo) : nullptr;
  }

  // R-C3: the live drawing (or style) is now the detached result.
  void verifyCommitted() const {
    bool same = false;
    if (m_tool.kind == Kind::Palette) {
      same = styleRecord(*m_target.level->getPalette(),
                         m_params.value("style_id").toInt()) == m_style;
    } else {
      const TImageP now = m_target.level->getFrame(m_target.frame, false);
      if (m_tool.kind == Kind::Vector)
        same =
            TVectorImageP(now) && strokeIds(*TVectorImageP(now)) == m_strokes;
      else
        same = now && sameTile(now->raster(), m_rect, m_tileAfter);
    }
    if (!same)
      throw Error("native_error",
                  "The live drawing differs from the detached tool's result "
                  "after the commit.",
                  {{"reason", "result_mismatch"}});
  }

  const DrawingTool& m_tool;
  QJsonObject m_params;
  ScratchClaim m_claim;
  Target m_target;
  TXshSimpleLevelP m_held;
  std::unique_ptr<PrivateCopy> m_copy;
  // compute()'s results.
  QJsonObject m_result;
  std::exception_ptr m_failure;
  bool m_published = false;
  TVectorImageP m_after, m_snapshot;
  std::vector<int> m_strokes;
  TRect m_rect;
  TRasterP m_tileBefore, m_tileAfter;
  TRect m_saveboxBefore, m_saveboxAfter;
  // finish()'s.
  bool m_changed = false;
  QJsonObject m_style;
};

}  // namespace

QJsonArray liveDrawingOperations() {
  QJsonArray result;
  for (const DrawingTool& tool : tools()) result.append(liveDescriptor(tool));
  return result;
}

QString detachedDrawingTool(const QString& method) {
  const DrawingTool* tool = findTool(method);
  return tool ? QString(tool->detached) : QString();
}

QStringList drawingBusyReasons() {
  QStringList reasons;
  if (QWidget::mouseGrabber()) reasons.append("pointer_held");
  return reasons;
}

std::shared_ptr<DomainJob> beginDrawingTool(SceneState& state,
                                            const QString& method,
                                            const QJsonObject& params) {
  const DrawingTool* tool = findTool(method);
  if (!tool) throw Error("method_not_found", "Unknown live drawing tool.");
  return std::make_shared<DrawingJob>(state, *tool, params);
}

/// Run one live drawing write in the open editor as one undo step, its three
/// steps on the calling thread (the service runs compute on a worker).
/// Args:
///   state: The service's GUI-thread registry.
///   method: A live drawing tool name.
///   params: The detached tool's input with a live level handle and the
///     live write fields.
/// Returns:
///   The detached result's fields with the live level handle, the live
///   receipt fields and `history`.
QJsonObject runDrawingTool(SceneState& state, const QString& method,
                           const QJsonObject& params) {
  const std::shared_ptr<DomainJob> job =
      beginDrawingTool(state, method, params);
  job->compute();
  return job->finish(state);
}

}  // namespace Live
}  // namespace GroundzeroAutomation
