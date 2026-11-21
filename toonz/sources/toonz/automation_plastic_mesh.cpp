#include "automation.h"
#include "automation_deformer.h"
#include "automation_drawing_common.h"
#include "automation_fx.h"
#include "automation_level_lifecycle.h"
#include "automation_plastic.h"
#include "automation_runtime.h"

#include "ext/meshbuilder.h"
#include "ext/meshutils.h"
#include "ext/plasticdeformerstorage.h"
#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tmeshimage.h"
#include "tofflinegl.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "tvectorrenderdata.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnfx.h"
#include "toonz/stage.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshmeshcolumn.h"
#include "toonz/txshsimplelevel.h"

#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int kMaxDrawings   = 4096;
constexpr int kMaxRasterSide = 2048;
constexpr int kMaxMeshes     = 64;
constexpr int kMaxVertices   = 4096;
constexpr int kMaxColumns    = 4096;
constexpr int kMaxLevels     = 256;
constexpr int kDefaultDpi    = 300;
constexpr double kFlexible   = 1.0;
constexpr double kRigid      = 1e4;
constexpr qint64 kDeadlineMs = 10000;

QJsonObject handleSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject integerSchema(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject numberSchema(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject arraySchema(const QJsonObject& items, int minimum, int maximum) {
  return {{"type", "array"},
          {"items", items},
          {"minItems", minimum},
          {"maxItems", maximum}};
}

QJsonObject strictSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject tool(const QString& name, const QString& description,
                 QJsonObject fields, QJsonArray required, bool writes) {
  fields.insert("document_id", handleSchema());
  fields.insert("expected_revision", handleSchema());
  required.prepend("expected_revision");
  required.prepend("document_id");
  if (writes) {
    fields.insert("operation_id", handleSchema());
    required.insert(2, "operation_id");
  }
  QJsonObject descriptor = operation(name, description, {}, {}, writes);
  descriptor.insert("inputSchema", strictSchema(fields, required));
  return descriptor;
}

// The meshify options every building tool takes (PA-1 bounds).
QJsonObject meshOptionFields() {
  return {{"edge_length_inch", numberSchema(0.01, 1)},
          {"margin_px", integerSchema(2, 64)},
          {"rasterization_dpi", integerSchema(1, 600)},
          {"max_vertices", integerSchema(16, 1000)}};
}

}  // namespace

void addPlasticMeshTools(QJsonArray& catalog) {
  QJsonObject create = meshOptionFields();
  create.insert("column_id", handleSchema());
  create.insert("name", boundedNameSchema(256, true));
  catalog.append(tool(
      "plastic.mesh.create",
      "Meshify a level column's drawings into a new mesh level and a mesh "
      "column wired as the editor's Create Mesh does: the mesh column takes "
      "the column's parent and the column becomes its child.",
      create,
      {"column_id", "name", "edge_length_inch", "margin_px", "max_vertices"},
      true));
  const QJsonObject drawing = DrawingCommon::drawingIdentity();
  catalog.append(tool(
      "plastic.mesh.inspect",
      "Read a mesh drawing's meshes: vertices in inches with their rigidity "
      "and triangles as vertex indices.",
      {{"level_id", handleSchema()}, {"drawing_id", drawing}},
      {"level_id", "drawing_id"}, false));
  QJsonObject remesh = meshOptionFields();
  remesh.insert("level_id", handleSchema());
  remesh.insert("drawing_ids", arraySchema(drawing, 1, kMaxDrawings));
  catalog.append(tool(
      "plastic.mesh.remesh",
      "Rebuild mesh drawings from the drawings their texture column shows, "
      "with new options; rigidity resets to flexible and skeleton vertices "
      "left outside the new mesh are listed.",
      remesh,
      {"level_id", "drawing_ids", "edge_length_inch", "margin_px",
       "max_vertices"},
      true));
  const QJsonObject vertex = strictSchema(
      {{"index", integerSchema(0, kMaxVertices - 1)},
       {"rigidity", QJsonObject{{"type", "string"},
                                {"enum", QJsonArray{"flexible", "rigid"}}}}},
      {"index", "rigidity"});
  catalog.append(tool(
      "plastic.rigidity.set",
      "Set mesh vertices flexible (1) or rigid (10000), the two values the "
      "editor's rigidity tool paints.",
      {{"level_id", handleSchema()},
       {"drawing_id", drawing},
       {"mesh_index", integerSchema(0, kMaxMeshes - 1)},
       {"vertices", arraySchema(vertex, 1, kMaxVertices)}},
      {"level_id", "drawing_id", "mesh_index", "vertices"}, true));
}

namespace {

// ---------------------------------------------------------------------------
// Building meshes as meshifypopup.cpp does, without its GUI.

struct MeshOptions final {
  double edgeInch = 0.2;
  int margin      = 5;
  double dpi      = kDefaultDpi;
  int maxVertices = 1000;
};

MeshOptions meshOptions(const QJsonObject& params) {
  MeshOptions options;
  options.edgeInch    = params.value("edge_length_inch").toDouble();
  options.margin      = params.value("margin_px").toInt();
  options.dpi         = params.value("rasterization_dpi").toInt(kDefaultDpi);
  options.maxVertices = params.value("max_vertices").toInt();
  return options;
}

QString sourceKind(TXshSimpleLevel* level) {
  switch (level ? level->getType() : NO_XSHLEVEL) {
  case OVL_XSHLEVEL:
    return "raster";
  case TZP_XSHLEVEL:
    return "toonz_raster";
  case PLI_XSHLEVEL:
    return "vector";
  default:
    throw Error("unsupported_level",
                "Meshes are made from raster, Toonz raster and vector "
                "levels; sub-xsheets and other kinds are not meshed.",
                {{"reason", "source_kind"}});
  }
}

// Vector sources need offscreen GL inside the worker (P10, PA-1).
void requireSourceRendering(Context& context, const QString& kind) {
  if (kind != "vector") return;
  const InWorkerGraphicsCheck check = ensureOffscreenGlCheck(context);
  if (!check.qualified())
    throw Error("render_unavailable",
                "Vector drawings are rasterized through offscreen OpenGL, "
                "which this worker cannot use.",
                {{"cause", "offscreen_gl_unavailable"},
                 {"offscreen_gl", check.toJson()}});
}

void checkEmptyDpi(TPointD& dpi) {
  if (dpi.x == 0.0 || dpi.y == 0.0) dpi.x = dpi.y = Stage::inch;
}

// One context for every vector drawing of a call (75 to 100 ms to create).
class VectorRasterizer final {
public:
  struct Placed final {
    TRect box;
    double scale = 1;
  };

  // The rendered box of a drawing at dpi, capped at 2,048 pixels a side and
  // enlarged by margin + 1 pixels (meshifypopup.cpp render()).
  static Placed place(const TVectorImageP& image, double dpi, int margin) {
    TRectD box = image->getBBox();
    if (box.x0 >= box.x1 || box.y0 >= box.y1) return {};
    double scale = dpi / Stage::inch;
    if (scale * box.getLx() > kMaxRasterSide ||
        scale * box.getLy() > kMaxRasterSide)
      scale =
          std::min(kMaxRasterSide / box.getLx(), kMaxRasterSide / box.getLy());
    box = (TScale(scale) * box).enlarge(margin + 1);
    return {TRect(tfloor(box.x0), tfloor(box.y0), tceil(box.x1) - 1,
                  tceil(box.y1) - 1),
            scale};
  }

  explicit VectorRasterizer(const TDimension& size) : m_size(size) {}

  TRaster32P render(const TVectorImageP& image, TPalette* palette,
                    const Placed& placed, TPointD& origin) {
    if (!m_gl) m_gl = std::make_unique<TOfflineGL>(m_size);
    origin = -convert(placed.box.getP00());
    m_gl->makeCurrent();
    m_gl->clear(TPixel32(0, 0, 0, 0));
    const TVectorRenderData data(TTranslation(origin) * TScale(placed.scale),
                                 TRect(placed.box.getSize()), palette, 0, true,
                                 true);
    m_gl->draw(image, data, false);
    const TRaster32P full = m_gl->getRaster();
    m_gl->doneCurrent();
    const TDimension size = placed.box.getSize();
    TRaster32P result(size);
    result->copy(full->extract(0, 0, size.lx - 1, size.ly - 1));
    return result;
  }

private:
  TDimension m_size;
  std::unique_ptr<TOfflineGL> m_gl;
};

struct BuiltMesh final {
  TFrameId fid;
  TMeshImageP mesh;
  int vertices = 0;
  int faces    = 0;
};

class MeshBuilder final {
public:
  MeshBuilder(TXshSimpleLevel* source, const MeshOptions& options)
      : m_source(source), m_options(options) {}

  // The size of the one GL context the vector drawings share.
  void prepare(const std::vector<TImageP>& images) {
    TDimension size(1, 1);
    for (const TImageP& image : images)
      if (const TVectorImageP vector = image) {
        const auto placed =
            VectorRasterizer::place(vector, m_options.dpi, m_options.margin);
        size.lx = std::max(size.lx, placed.box.getLx());
        size.ly = std::max(size.ly, placed.box.getLy());
      }
    m_rasterizer = std::make_unique<VectorRasterizer>(size);
  }

  BuiltMesh build(const TFrameId& fid, const TImageP& image) {
    TRasterP raster;
    TPointD origin, imageDpi, rasterDpi(m_options.dpi, m_options.dpi);
    sourceRaster(fid, image, raster, origin, imageDpi, rasterDpi);
    checkEmptyDpi(imageDpi);
    checkEmptyDpi(rasterDpi);
    TPointD levelDpi = m_source->getDpi();
    checkEmptyDpi(levelDpi);
    const TPointD shown =
        m_source->getType() == PLI_XSHLEVEL ? rasterDpi : levelDpi;
    MeshBuilderOptions options;
    options.m_margin                 = m_options.margin;
    options.m_targetEdgeLength       = m_options.edgeInch * shown.x;
    options.m_targetMaxVerticesCount = m_options.maxVertices;
    options.m_transparentColor       = m_source->getProperties()->whiteTransp()
                                           ? TPixel64::White
                                           : TPixel64::Transparent;
    TMeshImageP mesh                 = buildMesh(raster, options);
    transform(mesh, TScale(imageDpi.x / rasterDpi.x, imageDpi.y / rasterDpi.y) *
                        TTranslation(-origin));
    mesh->setDpi(imageDpi.x, imageDpi.y);
    return checked(fid, mesh);
  }

private:
  void sourceRaster(const TFrameId& fid, const TImageP& image, TRasterP& raster,
                    TPointD& origin, TPointD& imageDpi, TPointD& rasterDpi) {
    if (const TRasterImageP fullcolor = image) {
      raster = fullcolor->getRaster();
      fullcolor->getDpi(imageDpi.x, imageDpi.y);
    } else if (const TToonzImageP toonz = image) {
      raster = toonz->getRaster();
      toonz->getDpi(imageDpi.x, imageDpi.y);
    } else if (const TVectorImageP vector = image) {
      const auto placed =
          VectorRasterizer::place(vector, m_options.dpi, m_options.margin);
      if (placed.box.isEmpty()) refuseEmpty(fid);
      raster =
          m_rasterizer->render(vector, m_source->getPalette(), placed, origin);
      rasterDpi =
          TPointD(placed.scale * Stage::inch, placed.scale * Stage::inch);
      imageDpi = TPointD(Stage::inch, Stage::inch);
      return;
    }
    if (!raster) refuseEmpty(fid);
    if (raster->getLx() > kMaxRasterSide || raster->getLy() > kMaxRasterSide)
      throw Error("resource_limit",
                  "Raster drawings over 2,048 pixels a side are not meshed.",
                  {{"reason", "raster_side"},
                   {"drawing_id", DrawingCommon::frameJson(fid)}});
    origin    = raster->getCenterD();
    rasterDpi = imageDpi;
  }

  [[noreturn]] static void refuseEmpty(const TFrameId& fid) {
    throw Error("unsupported_geometry", "The drawing has nothing to mesh.",
                {{"reason", "empty_mesh"},
                 {"drawing_id", DrawingCommon::frameJson(fid)}});
  }

  // Squeezed, as the writer saves it, and rounded to what it keeps.
  static void storedForm(const TMeshImageP& mesh) {
    double dpiX = 0, dpiY = 0;
    mesh->getDpi(dpiX, dpiY);
    mesh->setDpi(automationStoredDouble(dpiX), automationStoredDouble(dpiY));
    for (const auto& part : mesh->meshes()) {
      part->squeeze();
      for (int index = 0; index < part->verticesCount(); ++index) {
        RigidPoint& point = part->vertex(index).P();
        point.x           = automationStoredDouble(point.x);
        point.y           = automationStoredDouble(point.y);
      }
    }
  }

  BuiltMesh checked(const TFrameId& fid, const TMeshImageP& mesh) const {
    BuiltMesh built{fid, mesh};
    if (!mesh || mesh->meshes().empty()) refuseEmpty(fid);
    storedForm(mesh);
    if (int(mesh->meshes().size()) > kMaxMeshes)
      throw Error("resource_limit", "The drawing makes more than 64 meshes.",
                  {{"reason", "mesh_count"},
                   {"drawing_id", DrawingCommon::frameJson(fid)}});
    for (const auto& part : mesh->meshes()) {
      if (part->facesCount() < 1) refuseEmpty(fid);
      built.vertices += part->verticesCount();
      built.faces += part->facesCount();
    }
    if (built.vertices > m_options.maxVertices)
      throw Error("resource_limit",
                  "The mesh has more vertices than max_vertices; raise "
                  "edge_length_inch or max_vertices.",
                  {{"reason", "vertex_budget"},
                   {"drawing_id", DrawingCommon::frameJson(fid)},
                   {"vertices", built.vertices},
                   {"max_vertices", m_options.maxVertices}});
    return built;
  }

  TXshSimpleLevel* m_source;
  MeshOptions m_options;
  std::unique_ptr<VectorRasterizer> m_rasterizer;
};

void requireDeadline(const QElapsedTimer& clock) {
  if (clock.elapsed() > kDeadlineMs)
    throw Error("deadline_exceeded",
                "Meshing did not finish within 10 seconds; mesh fewer "
                "drawings at a time or use a longer edge.");
}

std::vector<BuiltMesh> buildMeshes(Context& context, TXshSimpleLevel* source,
                                   const std::vector<TFrameId>& fids,
                                   const MeshOptions& options) {
  requireSourceRendering(context, sourceKind(source));
  std::vector<TImageP> images;
  for (const TFrameId& fid : fids)
    images.push_back(DrawingCommon::imageFor(source, fid));
  MeshBuilder builder(source, options);
  builder.prepare(images);
  QElapsedTimer clock;
  clock.start();
  std::vector<BuiltMesh> result;
  for (std::size_t index = 0; index < fids.size(); ++index) {
    result.push_back(builder.build(fids[index], images[index]));
    requireDeadline(clock);
  }
  return result;
}

QJsonObject builtJson(const BuiltMesh& built) {
  return {{"drawing_id", DrawingCommon::frameJson(built.fid)},
          {"vertices", built.vertices},
          {"faces", built.faces}};
}

// ---------------------------------------------------------------------------
// plastic.mesh.create

struct Exposure final {
  TXshSimpleLevel* level = nullptr;
  std::vector<TFrameId> fids;
  std::vector<std::pair<int, TFrameId>> cells;
};

[[noreturn]] void refuseTexture(const QString& reason, const QString& message) {
  throw Error("unsupported_target", message, {{"reason", reason}});
}

TXshLevelColumn* textureColumn(Document& document, const QJsonObject& params) {
  TXshColumn* found = document.column(requiredString(params, "column_id"));
  auto* column      = found ? found->getLevelColumn() : nullptr;
  if (!column || !column->getLevelColumnFx())
    refuseTexture("not_a_level_column", "Meshes are made from level columns.");
  TXsheet* sheet = document.scene->getXsheet();
  if (column->getXsheet() != sheet || column->getIndex() < 0)
    refuseTexture("not_in_sheet",
                  "The column is not in the document's current sheet.");
  automationRequireColumnEditable(document, column->getLevelColumnFx());
  if (column->isTimeRemapActive())
    refuseTexture("time_remap_active",
                  "The mesh reads raw cells and the texture remapped ones; "
                  "remove the column's time remap first.");
  TStageObject* object =
      sheet->getStageObject(TStageObjectId::ColumnId(column->getIndex()));
  if (object->getParentHandle().rfind("H", 0) == 0)
    refuseTexture("hook_parent_handle",
                  "A hook parent handle keeps Plastic from ever deforming the "
                  "column; set another handle with object.handles.set first.");
  const TStageObjectId parent = object->getParent();
  if (parent.isColumn() && sheet->getColumn(parent.getIndex()) &&
      sheet->getColumn(parent.getIndex())->getMeshColumn())
    refuseTexture("already_meshed",
                  "The column is already the texture of a mesh column.");
  return column;
}

Exposure columnExposure(TXshLevelColumn* column) {
  Exposure exposure;
  int first = 0, last = -1;
  if (!column->isEmpty()) column->getRange(first, last);
  std::set<TFrameId> seen;
  for (int row = first; row <= last; ++row) {
    const TXshCell cell = column->getCell(row);
    if (cell.isEmpty()) continue;
    if (!cell.getSimpleLevel() ||
        (exposure.level && cell.getSimpleLevel() != exposure.level))
      refuseTexture("mixed_levels",
                    "Mesh one level at a time: the column shows several "
                    "levels or a sub-xsheet.");
    exposure.level = cell.getSimpleLevel();
    exposure.cells.emplace_back(row, cell.getFrameId());
    if (seen.insert(cell.getFrameId()).second)
      exposure.fids.push_back(cell.getFrameId());
  }
  if (!exposure.level)
    refuseTexture("empty_column", "The column has no drawings to mesh.");
  if (int(exposure.fids.size()) > kMaxDrawings)
    throw Error("resource_limit", "The column shows more than 4096 drawings.");
  return exposure;
}

QString meshLevelName(Document& document, const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  TLevelSet* cast    = document.scene->getLevelSet();
  if (cast->getLevel(name.toStdWString()))
    throw Error("name_conflict", "A level already has that name.",
                {{"name", name}});
  if (cast->getLevelCount() >= kMaxLevels)
    throw Error("resource_limit", "The scene already has 256 levels.");
  if (document.scene->getXsheet()->getColumnCount() >= kMaxColumns)
    throw Error("resource_limit", "The sheet already has 4096 columns.");
  return name;
}

// The mesh level's DPI is its meshes' DPI, stored as a custom DPI: the
// editor copies the texture level's DPI policy (meshifypopup.cpp
// createMeshLevel), but an image policy is not saved for mesh levels, whose
// files carry no level DPI, so a reopened level would lose it.
TXshSimpleLevel* createMeshLevel(ToonzScene& scene, const QString& name,
                                 const TMeshImageP& first) {
  TXshSimpleLevel* level =
      scene.createNewLevel(MESH_XSHLEVEL, name.toStdWString())
          ->getSimpleLevel();
  double dpiX = 0, dpiY = 0;
  first->getDpi(dpiX, dpiY);
  LevelProperties* properties = level->getProperties();
  properties->setDpiPolicy(LevelProperties::DP_CustomDpi);
  properties->setDpi(TPointD(dpiX, dpiY));
  return level;
}

// The mesh column goes right of the texture column, takes its parent and
// parent handle, and the texture column becomes its child, keeping its own
// parent handle (meshifypopup.cpp makeMeshColumn).
TXshColumn* wireMeshColumn(TXsheet* sheet, int textureIndex) {
  const int meshIndex = textureIndex + 1;
  sheet->insertColumn(meshIndex, new TXshMeshColumn);
  TStageObject* texture =
      sheet->getStageObject(TStageObjectId::ColumnId(textureIndex));
  TStageObject* mesh =
      sheet->getStageObject(TStageObjectId::ColumnId(meshIndex));
  mesh->setParent(texture->getParent());
  mesh->setParentHandle(texture->getParentHandle());
  mesh->setName(texture->getName() + "_mesh");
  texture->setParent(TStageObjectId::ColumnId(meshIndex));
  return sheet->getColumn(meshIndex);
}

QJsonValue createMesh(Context& context, const QJsonObject& params) {
  Document& document       = automationDeformerDocument(context, params);
  TXshLevelColumn* texture = textureColumn(document, params);
  const Exposure exposure  = columnExposure(texture);
  const QString kind       = sourceKind(exposure.level);
  const QString name       = meshLevelName(document, params);
  const std::vector<BuiltMesh> built =
      buildMeshes(context, exposure.level, exposure.fids, meshOptions(params));
  context.markMutationStarted();
  TXsheet* sheet = document.scene->getXsheet();
  TXshSimpleLevel* level =
      createMeshLevel(*document.scene, name, built.front().mesh);
  QJsonArray meshes;
  for (const BuiltMesh& mesh : built) {
    level->setFrame(mesh.fid, TImageP(mesh.mesh.getPointer()));
    meshes.append(builtJson(mesh));
  }
  const QString textureId = document.idForColumn(texture);
  TXshColumn* column      = wireMeshColumn(sheet, texture->getIndex());
  for (const auto& [row, fid] : exposure.cells)
    sheet->setCell(row, column->getIndex(), TXshCell(level, fid));
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"operation_id", params.value("operation_id")},
                     {"mesh_level_id", document.idForLevel(level)},
                     {"mesh_column_id", document.idForColumn(column)},
                     {"texture_column_id", textureId},
                     {"source_kind", kind},
                     {"meshes", meshes}};
}

// ---------------------------------------------------------------------------
// Mesh levels and drawings.

TXshSimpleLevel* meshLevel(Document& document, const QJsonObject& params) {
  TXshLevel* found       = document.level(requiredString(params, "level_id"));
  TXshSimpleLevel* level = found ? found->getSimpleLevel() : nullptr;
  if (!level || level->getType() != MESH_XSHLEVEL)
    throw Error("unsupported_level", "The level is not a mesh level.",
                {{"reason", "not_a_mesh_level"}});
  return level;
}

TMeshImageP meshImage(TXshSimpleLevel* level, const TFrameId& fid) {
  const TMeshImageP image = DrawingCommon::imageFor(level, fid);
  if (!image)
    throw Error("asset_unavailable", "The mesh drawing could not be loaded.");
  return image;
}

void requireMeshLevelEditable(Document& document, TXshSimpleLevel* level) {
  requireEditableUsage(document, scanLevelUsage(document, level));
}

// Replaces a mesh drawing and releases the deformer caches of the one it
// replaces (PA-7; plasticdeformerstorage.h).
void replaceMesh(TXshSimpleLevel* level, const TFrameId& fid,
                 const TMeshImageP& mesh) {
  const TMeshImageP old = level->getFrame(fid, false);
  level->setFrame(fid, TImageP(mesh.getPointer()));
  if (old)
    PlasticDeformerStorage::instance()->releaseMeshData(old.getPointer());
}

QJsonValue inspectMesh(Context& context, const QJsonObject& params) {
  Document& document     = automationDeformerDocument(context, params);
  TXshSimpleLevel* level = meshLevel(document, params);
  const TMeshImageP image =
      meshImage(level, DrawingCommon::frameId(params, "drawing_id"));
  double dpiX = 0, dpiY = 0;
  image->getDpi(dpiX, dpiY);
  if (dpiX <= 0 || dpiY <= 0) dpiX = dpiY = Stage::inch;
  QJsonArray meshes;
  for (const auto& part : image->meshes()) {
    if (part->verticesCount() > kMaxVertices)
      throw Error("resource_limit", "A mesh has more than 4096 vertices.");
    QJsonArray vertices, faces;
    for (int index = 0; index < part->verticesCount(); ++index) {
      const RigidPoint& point = part->vertex(index).P();
      vertices.append(QJsonObject{{"index", index},
                                  {"x", point.x / dpiX},
                                  {"y", point.y / dpiY},
                                  {"rigidity", point.rigidity}});
    }
    for (int face = 0; face < part->facesCount(); ++face) {
      int a = 0, b = 0, c = 0;
      part->faceVertices(face, a, b, c);
      faces.append(QJsonArray{a, b, c});
    }
    meshes.append(QJsonObject{{"vertices", vertices}, {"faces", faces}});
  }
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"meshes", meshes}};
}

QJsonValue setRigidity(Context& context, const QJsonObject& params) {
  Document& document        = automationDeformerDocument(context, params);
  TXshSimpleLevel* level    = meshLevel(document, params);
  const TFrameId fid        = DrawingCommon::frameId(params, "drawing_id");
  const TMeshImageP current = meshImage(level, fid);
  requireMeshLevelEditable(document, level);
  const int index = params.value("mesh_index").toInt();
  if (index >= int(current->meshes().size()))
    throw Error(
        "invalid_params", "The drawing has no mesh at mesh_index.",
        {{"reason", "mesh_index"}, {"meshes", int(current->meshes().size())}});
  TMeshImageP edited(static_cast<TMeshImage*>(current->cloneImage()));
  TTextureMesh& mesh = *edited->meshes()[index];
  int changed        = 0;
  for (const QJsonValue& value : params.value("vertices").toArray()) {
    const QJsonObject vertex = value.toObject();
    const int at             = vertex.value("index").toInt();
    if (at >= mesh.verticesCount())
      throw Error("invalid_params", "The mesh has no vertex at that index.",
                  {{"reason", "vertex_index"}, {"index", at}});
    const double rigidity =
        vertex.value("rigidity").toString() == "rigid" ? kRigid : kFlexible;
    if (mesh.vertex(at).P().rigidity == rigidity) continue;
    mesh.vertex(at).P().rigidity = rigidity;
    ++changed;
  }
  if (changed) {
    context.markMutationStarted();
    replaceMesh(level, fid, edited);
  }
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"operation_id", params.value("operation_id")},
                     {"changed_vertices", changed}};
}

// ---------------------------------------------------------------------------
// plastic.mesh.remesh

// The texture drawing a mesh drawing shows over: at the first top-sheet row
// where a mesh column exposes it, the cell of that column's first texture
// child (meshifypopup.cpp firstChildLevelColumn).
struct Texture final {
  TXshSimpleLevel* level = nullptr;
  TFrameId fid;
};

Texture textureFor(TXsheet* sheet, TXshSimpleLevel* mesh, const TFrameId& fid) {
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    TXshColumn* found = sheet->getColumn(column);
    if (!found || !found->getMeshColumn() || found->isEmpty()) continue;
    int first = 0, last = -1;
    found->getRange(first, last);
    for (int row = first; row <= last; ++row) {
      const TXshCell cell = sheet->getCell(row, column);
      if (cell.getSimpleLevel() != mesh || cell.getFrameId() != fid) continue;
      for (int child = 0; child < sheet->getColumnCount(); ++child) {
        TStageObject* object =
            sheet->getStageObject(TStageObjectId::ColumnId(child));
        if (!sheet->getColumn(child) ||
            !sheet->getColumn(child)->getLevelColumn() ||
            object->getParent() != TStageObjectId::ColumnId(column))
          continue;
        const TXshCell texture = sheet->getCell(row, child);
        if (texture.getSimpleLevel())
          return {texture.getSimpleLevel(), texture.getFrameId()};
      }
    }
  }
  throw Error("unsupported_target",
              "No texture column shows a drawing over this mesh drawing.",
              {{"reason", "no_texture"},
               {"drawing_id", DrawingCommon::frameJson(fid)}});
}

bool insideMesh(const TMeshImage& image, const TPointD& point) {
  for (const auto& part : image.meshes())
    if (part->faceContaining(point) >= 0) return true;
  return false;
}

// A skeleton point (stage units) in a mesh's pixels, as PlasticDeformerFx
// maps it.
TPointD meshPoint(const TMeshImage& image, const TPointD& point) {
  double x = 0, y = 0;
  image.getDpi(x, y);
  return TPointD(point.x * x / Stage::inch, point.y * y / Stage::inch);
}

// Skeleton vertices of every mesh column showing one of the rebuilt
// drawings whose rest position no rebuilt mesh contains.
QJsonArray verticesOutside(Document& document, TXshSimpleLevel* level,
                           const std::vector<BuiltMesh>& built) {
  QJsonArray outside;
  TXsheet* sheet = document.scene->getXsheet();
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    TXshColumn* found = sheet->getColumn(column);
    if (!found || !found->getMeshColumn()) continue;
    const SkDP deformation =
        sheet->getStageObject(TStageObjectId::ColumnId(column))
            ->getPlasticSkeletonDeformation();
    if (!deformation) continue;
    std::set<QString> names;
    for (const BuiltMesh& mesh : built) {
      if (!automationColumnShows(found, level, mesh.fid)) continue;
      PlasticSkeletonDeformation::skelId_iterator id, end;
      deformation->skeletonIds(id, end);
      for (; id != end; ++id) {
        const PlasticSkeletonP skeleton = deformation->skeleton(*id);
        for (const auto& vertex : skeleton->vertices())
          if (!insideMesh(*mesh.mesh, meshPoint(*mesh.mesh, vertex.P())))
            names.insert(vertex.name());
      }
    }
    for (const QString& name : names)
      outside.append(QJsonObject{{"column_id", document.idForColumn(found)},
                                 {"vertex_name", name}});
  }
  return outside;
}

QJsonValue remeshDrawings(Context& context, const QJsonObject& params) {
  Document& document     = automationDeformerDocument(context, params);
  TXshSimpleLevel* level = meshLevel(document, params);
  requireMeshLevelEditable(document, level);
  const MeshOptions options = meshOptions(params);
  std::vector<BuiltMesh> built;
  std::set<TFrameId> seen;
  QElapsedTimer clock;
  clock.start();
  for (const QJsonValue& value : params.value("drawing_ids").toArray()) {
    const TFrameId fid =
        DrawingCommon::frameId(QJsonObject{{"drawing_id", value}});
    meshImage(level, fid);
    if (!seen.insert(fid).second)
      throw Error("invalid_params", "A drawing is listed twice.",
                  {{"reason", "duplicate_drawing"}});
    const Texture texture = textureFor(document.scene->getXsheet(), level, fid);
    std::vector<BuiltMesh> one =
        buildMeshes(context, texture.level, {texture.fid}, options);
    one.front().fid = fid;
    built.push_back(one.front());
    requireDeadline(clock);
  }
  const QJsonArray outside = verticesOutside(document, level, built);
  QJsonArray drawings;
  for (const BuiltMesh& mesh : built) {
    // A rebuild equal to the stored mesh (rigidity included) changes nothing.
    if (automationMeshDigest(TImageP(mesh.mesh.getPointer())) !=
        automationMeshDigest(level->getFrame(mesh.fid, false))) {
      context.markMutationStarted();
      replaceMesh(level, mesh.fid, mesh.mesh);
    }
    QJsonObject entry = builtJson(mesh);
    entry.insert("meshes", int(mesh.mesh->meshes().size()));
    drawings.append(entry);
  }
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"operation_id", params.value("operation_id")},
                     {"drawings", drawings},
                     {"rigidity_reset", true},
                     {"skeleton_vertices_outside", outside}};
}

}  // namespace

bool automationColumnShows(TXshColumn* column, TXshSimpleLevel* level,
                           const TFrameId& fid) {
  int first = 0, last = -1;
  if (!column || column->isEmpty()) return false;
  column->getRange(first, last);
  auto* cells = column->getCellColumn();
  for (int row = first; cells && row <= last; ++row) {
    const TXshCell cell = cells->getCell(row);
    if (cell.getSimpleLevel() == level && cell.getFrameId() == fid) return true;
  }
  return false;
}

QJsonValue executePlasticMesh(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method == "plastic.mesh.create") return createMesh(context, params);
  if (method == "plastic.mesh.inspect") return inspectMesh(context, params);
  if (method == "plastic.mesh.remesh") return remeshDrawings(context, params);
  if (method == "plastic.rigidity.set") return setRigidity(context, params);
  throw Error("method_not_found", "Unknown Plastic mesh tool.");
}

}  // namespace GroundzeroAutomation
