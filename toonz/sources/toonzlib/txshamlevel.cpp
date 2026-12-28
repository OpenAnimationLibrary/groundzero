#include "toonz/txshamlevel.h"
#include "amaction.h"
#include "ambones.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "tstream.h"
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <charconv>
#include <set>
#include <unordered_map>

DEFINE_CLASS_CODE(TXshAMLevel, 55)
PERSIST_IDENTIFIER(TXshAMLevel, "amModelLevel")

namespace {
const int DefaultStyle = 1;
const otam::Color DefaultSurface{{0.65f, 0.65f, 0.65f}};

TPixel32 styleColor(const otam::Color &color, float opacity = 1.f) {
  return TPixel32(std::lround(color[0] * 255), std::lround(color[1] * 255),
                  std::lround(color[2] * 255), std::lround(opacity * 255));
}

std::string membershipKey(const otam::Group &group) {
  auto points = group.points;
  std::sort(points.begin(), points.end());
  points.erase(std::unique(points.begin(), points.end()), points.end());
  QCryptographicHash hash(QCryptographicHash::Sha256);
  for (auto id : points) {
    hash.addData(QByteArray::number(qulonglong(id)));
    hash.addData(",", 1);
  }
  return hash.result().toHex().toStdString();
}
TXshAMLevel::PointValue pointValue(const otam::ControlPoint &point) {
  return {point.position, point.bias};
}

bool validPointValue(const TXshAMLevel::PointValue &value) {
  const auto finite = [](double n) { return std::isfinite(n); };
  return std::all_of(value.position.begin(), value.position.end(), finite) &&
         std::all_of(value.bias.begin(), value.bias.end(), finite);
}
}  // namespace

AMModelRepairNeeded::AMModelRepairNeeded(const std::string &message,
                                         otam::MixedBiasRepair repair)
    : TException(message), repair(std::move(repair)) {}
AMModelRepairNeeded::~AMModelRepairNeeded() = default;

TXshAMLevel::TXshAMLevel(std::wstring name)
    : TXshLevel(m_classCode, name), m_palette(new TPalette) {
  m_type = AM_XSHLEVEL;
  m_palette->getStyle(DefaultStyle)->setMainColor(styleColor(DefaultSurface));
  m_palette->getStyle(DefaultStyle)->setName(L"Default Surface");
}
TXshAMLevel::~TXshAMLevel() = default;
void TXshAMLevel::setPath(const TFilePath &path, bool keepCached) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_path == path) return;
  m_path = path;
  if (keepCached) return;  // Re-encode the same physical source after Save As.
  m_document.reset();
  m_editableModel.reset();
  m_mesh.reset();
  m_renderMesh.reset();
  m_renderPalette.reset();
  m_colorOverrides.clear();
  m_actionSample = {};
  m_deformationSample = {};
  m_revision.clear();
  m_error.clear();
}
void TXshAMLevel::getFids(std::vector<TFrameId> &fids) const {
  if (!isEmpty()) fids.push_back(TFrameId(1));
}
void TXshAMLevel::loadData(TIStream &is) {
  std::string tag;
  while (is.matchTag(tag)) {
    if (tag == "name") {
      std::wstring name;
      is >> name;
      setName(name);
    } else if (tag == "path")
      is >> m_path;
    else if (tag == "surfacePalette") {
      m_palette->loadData(is);
      if (m_palette->getStyleCount() <= DefaultStyle)
        throw TException("A:M palette: missing default surface style");
    } else if (tag == "surfaceStyles") {
      std::string child;
      while (is.matchTag(child)) {
        if (child != "group")
          throw TException("A:M palette: expected a group binding");
        std::string key, token;
        int alpha                 = 255;
        const bool hasSourceAlpha = is.getTagParam("sourceAlpha", token);
        if (hasSourceAlpha) {
          const auto end    = token.data() + token.size();
          const auto parsed = std::from_chars(token.data(), end, alpha);
          if (parsed.ec != std::errc() || parsed.ptr != end || alpha < 0 ||
              alpha > 255)
            throw TException("A:M palette: invalid source alpha");
        }
        int id, red, green, blue;
        is >> key >> id >> red >> green >> blue;
        if (id <= DefaultStyle || id >= 4096 || red < 0 || red > 255 ||
            green < 0 || green > 255 || blue < 0 || blue > 255 ||
            m_groupStyles.size() >= 4094)
          throw TException("A:M palette: invalid group binding");
        const TPixel32 source(red, green, blue, alpha);
        m_groupStyles.emplace(key, SurfaceStyle{id, source, hasSourceAlpha});
        is.closeChild();
      }
    } else if (tag == "controlPointEdits") {
      if (!m_editRevision.empty())
        throw TException("A:M level: duplicate control point edits");
      is >> m_editRevision;
      if (m_editRevision.size() != 64 ||
          m_editRevision.find_first_not_of("0123456789abcdef") !=
              std::string::npos)
        throw TException("A:M level: invalid control point source revision");
      const auto readNumber = [&] {
        std::string token;
        is >> token;
        bool ok;
        const double n = QByteArray::fromStdString(token).toDouble(&ok);
        if (!ok || !std::isfinite(n))
          throw TException("A:M level: invalid control point value");
        return n;
      };
      std::string child;
      while (is.matchTag(child)) {
        if (child != "point" || m_pointEdits.size() >= otam::Limits().records)
          throw TException("A:M level: invalid control point edit record");
        std::string token;
        is >> token;
        otam::Id id       = 0;
        const auto end    = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, id);
        if (parsed.ec != std::errc() || parsed.ptr != end)
          throw TException("A:M level: invalid control point ID");
        PointValue value;
        for (auto &n : value.position) n = readNumber();
        for (auto &n : value.bias) n = readNumber();
        if (!m_pointEdits.emplace(id, value).second)
          throw TException("A:M level: duplicate control point ID");
        is.closeChild();
      }
    } else if (tag == "pointSelectionGroups") {
      if (!m_pointGroupRevision.empty())
        throw TException("A:M level: duplicate selection group block");
      is >> m_pointGroupRevision;
      if (m_pointGroupRevision.size() != 64 ||
          m_pointGroupRevision.find_first_not_of("0123456789abcdef") !=
              std::string::npos)
        throw TException("A:M level: invalid selection group revision");
      std::string child;
      std::size_t total = 0;
      while (is.matchTag(child)) {
        if (child != "group" || m_pointGroups.size() >= 1024)
          throw TException("A:M level: invalid selection group");
        std::wstring name;
        is >> name;
        if (name.empty() || name.size() > 80 || m_pointGroups.count(name))
          throw TException("A:M level: invalid selection group name");
        std::vector<otam::Id> ids;
        std::set<otam::Id> unique;
        while (!is.eos()) {
          if (++total > otam::Limits().records)
            throw TException("A:M level: selection group limit exceeded");
          std::string token;
          is >> token;
          otam::Id id       = 0;
          const auto end    = token.data() + token.size();
          const auto parsed = std::from_chars(token.data(), end, id);
          if (parsed.ec != std::errc() || parsed.ptr != end ||
              !unique.insert(id).second)
            throw TException("A:M level: invalid selection group point");
          ids.push_back(id);
        }
        if (ids.empty()) throw TException("A:M level: empty selection group");
        m_pointGroups.emplace(std::move(name), std::move(ids));
        is.closeChild();
      }
    } else
      throw TException("A:M level: unknown scene tag " + tag);
    is.closeChild();
  }
}
void TXshAMLevel::saveData(TOStream &os) {
  std::lock_guard<std::mutex> lock(m_mutex);
  os.child("name") << getName();
  os.child("path") << m_path;
  os.openChild("surfacePalette");
  m_palette->saveData(os);
  os.closeChild();
  if (!m_groupStyles.empty()) {
    os.openChild("surfaceStyles");
    for (const auto &[key, binding] : m_groupStyles) {
      // Retain the RGB payload so older readers can ignore the new attribute.
      const auto &source = binding.sourceColor;
      std::map<std::string, std::string> attributes;
      if (binding.hasSourceAlpha)
        attributes["sourceAlpha"] = std::to_string(source.m);
      os.openChild("group", attributes);
      os << key << binding.id << int(source.r) << int(source.g)
         << int(source.b);
      os.closeChild();
    }
    os.closeChild();
  }
  if (!m_pointGroups.empty()) {
    os.openChild("pointSelectionGroups");
    os << m_pointGroupRevision;
    for (const auto &[name, ids] : m_pointGroups) {
      os.openChild("group");
      os << name;
      for (auto id : ids) os << std::to_string(id);
      os.closeChild();
    }
    os.closeChild();
  }
  if (!m_pointEdits.empty()) {
    os.openChild("controlPointEdits");
    os << m_editRevision;
    for (const auto &[id, value] : m_pointEdits) {
      os.openChild("point");
      os << std::to_string(id);
      for (auto n : value.position)
        os << QByteArray::number(n, 'g', 17).toStdString();
      for (auto n : value.bias)
        os << QByteArray::number(n, 'g', 17).toStdString();
      os.closeChild();
    }
    os.closeChild();
  }
}
void TXshAMLevel::load() {
  const TFilePath path =
      getScene() ? getScene()->decodeFilePath(m_path) : m_path;
  try {
    QFile file(QString::fromStdWString(path.getWideString()));
    if (!file.open(QIODevice::ReadOnly))
      throw std::runtime_error("cannot open model source");
    const qint64 budget = qint64(otam::Limits().bytes);
    if (file.size() <= 0 || file.size() > budget)
      throw std::runtime_error("model source exceeds size limit or is empty");
    const QByteArray bytes = file.read(budget + 1);
    if (bytes.size() > budget || file.error() != QFileDevice::NoError)
      throw std::runtime_error(
          "model source read failed or exceeded size limit");
    auto doc = std::make_shared<otam::Document>(
        otam::parse(std::string(bytes.constData(), std::size_t(bytes.size()))));
    if (doc->models.size() != 1)
      throw std::runtime_error(
          "multiple models require a project importer; source is unchanged");
    const auto revision =
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)
            .toHex()
            .toStdString();
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto &source    = doc->models.front();
    auto model            = std::shared_ptr<const otam::Model>(doc, &source);
    auto warnings         = doc->warnings;
    const bool staleEdits = !m_pointEdits.empty() && m_editRevision != revision;
    if (staleEdits) {
      warnings.push_back(
          "A:M source changed. Control point edits are suspended until the "
          "original source is restored.");
    } else if (!m_pointEdits.empty()) {
      auto edited         = std::make_shared<otam::Model>(source);
      std::size_t applied = 0;
      for (std::size_t i = 0; i < edited->points.size(); ++i) {
        auto &point     = edited->points[i];
        const auto edit = m_pointEdits.find(point.id);
        if (edit == m_pointEdits.end()) continue;
        if ((point.head != i || point.isSplineHook) &&
            edit->second.position != point.position)
          throw std::runtime_error("an attached point cannot own a position");
        point.position = edit->second.position;
        point.bias     = edit->second.bias;
        ++applied;
      }
      if (applied != m_pointEdits.size())
        throw std::runtime_error("control point edit refers to an unknown ID");
      otam::updateSplineHooks(*edited);
      model = std::move(edited);
    }
    auto mesh =
        std::make_shared<otam::Mesh>(otam::previewMesh(*model, warnings));
    if (mesh->triangles.empty() && mesh->splines.empty())
      throw std::runtime_error("no renderable patches or splines");
    for (const auto &warning : mesh->warnings)
      qWarning().noquote() << "A:M model:" << QString::fromStdString(warning);
    refreshPalette(source, revision);
    m_editableModel = staleEdits ? nullptr : std::move(model);
    m_document = std::move(doc);
    m_mesh     = std::move(mesh);
    m_renderMesh = m_mesh;
    m_colorOverrides.clear();
    m_actionSample = {};
    m_deformationSample = {};
    updatePaletteColorsLocked();
    m_revision = revision;
    m_error.clear();
  } catch (std::exception &e) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Do not silently render stale geometry after a failed explicit reload.
    m_document.reset();
    m_editableModel.reset();
    m_mesh.reset();
    m_renderMesh.reset();
    m_renderPalette.reset();
    m_colorOverrides.clear();
    m_actionSample = {};
    m_deformationSample = {};
    m_revision.clear();
    m_error = "A:M model " + path.getQString().toStdString() + ": " + e.what();
    if (auto *mixedBias = dynamic_cast<otam::MixedBiasError *>(&e))
      throw AMModelRepairNeeded(m_error, std::move(mixedBias->repair));
    throw TException(m_error);
  }
}
std::shared_ptr<const otam::Document> TXshAMLevel::document() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_document;
}
std::shared_ptr<const otam::Model> TXshAMLevel::editableModel() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_editableModel;
}

bool TXshAMLevel::setControlPoint(otam::Id id, const PointValue &value,
                                  const std::string &sourceRevision) {
  return setControlPoints({{id, value}}, sourceRevision);
}

TXshAMLevel::PointGroups TXshAMLevel::pointGroups() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return !m_revision.empty() && m_pointGroupRevision == m_revision
             ? m_pointGroups
             : PointGroups{};
}

bool TXshAMLevel::setPointGroups(const PointGroups &groups,
                                 const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || m_revision.empty() || sourceRevision != m_revision ||
      groups.size() > 1024)
    return false;
  std::set<otam::Id> heads;
  const auto &points = m_editableModel->points;
  for (std::size_t i = 0; i < points.size(); ++i)
    if (points[i].head == i && !points[i].isSplineHook)
      heads.insert(points[i].id);
  std::size_t total = 0;
  for (const auto &[name, ids] : groups) {
    if (name.empty() || name.size() > 80 || ids.empty()) return false;
    std::set<otam::Id> unique;
    for (auto id : ids)
      if (++total > otam::Limits().records || !heads.count(id) ||
          !unique.insert(id).second)
        return false;
  }
  m_pointGroups        = groups;
  m_pointGroupRevision = groups.empty() ? std::string{} : m_revision;
  return true;
}

bool TXshAMLevel::setControlPoints(const PointValues &values,
                                   const std::string &sourceRevision) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || sourceRevision != m_revision || values.empty())
    return false;

  const auto &source = m_document->models.front();
  if (values.size() > source.points.size()) return false;
  std::unordered_map<otam::Id, const PointValue *> requested;
  requested.reserve(values.size());
  for (const auto &[id, value] : values)
    if (!validPointValue(value) || !requested.emplace(id, &value).second)
      return false;

  std::vector<std::pair<std::size_t, const PointValue *>> changed;
  changed.reserve(values.size());
  for (std::size_t i = 0; i < source.points.size() && !requested.empty(); ++i) {
    const auto &point = source.points[i];
    const auto it     = requested.find(point.id);
    if (it == requested.end()) continue;
    const auto &value = *it->second;
    if (point.head != i && point.position != value.position) return false;
    if (point.isSplineHook &&
        m_editableModel->points[i].position != value.position)
      return false;
    if (!(pointValue(m_editableModel->points[i]) == value))
      changed.emplace_back(i, &value);
    requested.erase(it);
  }
  if (!requested.empty() || changed.empty()) return false;

  auto model = std::make_shared<otam::Model>(*m_editableModel);
  std::map<otam::Id, PointValue> replacements;
  for (const auto &[i, value] : changed) {
    auto &point    = model->points[i];
    point.position = value->position;
    point.bias     = value->bias;
    const PointValue stored{
        point.isSplineHook ? source.points[i].position : value->position,
        value->bias};
    if (!(pointValue(source.points[i]) == stored))
      replacements.emplace(point.id, stored);
  }
  auto editRevision = m_revision;
  auto overrides    = paletteColorOverridesLocked(
         m_renderPalette ? *m_renderPalette : *m_palette);
  std::shared_ptr<const otam::Mesh> mesh, renderMesh;
  try {
    otam::updateSplineHooks(*model);
    mesh = std::make_shared<otam::Mesh>(
        otam::previewMesh(*model, m_document->warnings));
    renderMesh = meshWithColorsLocked(mesh, overrides);
  } catch (const std::runtime_error &e) {
    qWarning().noquote() << "A:M control point edits:" << e.what();
    return false;
  }

  // Publish the model, serialized edits and render snapshot together.
  for (const auto &change : changed)
    m_pointEdits.erase(source.points[change.first].id);
  m_pointEdits.merge(replacements);
  if (m_pointEdits.empty()) editRevision.clear();
  m_editRevision   = std::move(editRevision);
  m_editableModel = std::move(model);
  m_mesh          = std::move(mesh);
  m_renderMesh     = std::move(renderMesh);
  m_colorOverrides = std::move(overrides);
  m_actionSample   = {};
  m_deformationSample = {};
  return true;
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::mesh() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_mesh;
}
std::string TXshAMLevel::revision() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_revision;
}
std::string TXshAMLevel::error() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_error;
}

void TXshAMLevel::refreshPalette(const otam::Model &model,
                                 const std::string &revision) {
  m_palette->setPaletteName(getName());
  auto *page = m_palette->getPage(0);
  if (!page) page = m_palette->addPage(L"Surfaces");
  m_palette->getStyle(DefaultStyle)->setName(L"Default Surface");
  if (!m_palette->getStylePage(DefaultStyle)) page->addStyle(DefaultStyle);

  // Match unique control-point memberships across renames and source
  // reordering. When several groups have the same membership, also use their
  // names. Identical duplicates are only safe to match within the same file
  // revision.
  std::vector<std::string> keys(model.groups.size());
  std::map<std::string, int> counts;
  for (std::size_t i = 0; i < model.groups.size(); ++i) {
    if (!model.groups[i].hasColor) continue;
    keys[i] = membershipKey(model.groups[i]);
    ++counts[keys[i]];
  }
  std::map<std::string, int> namedCounts;
  for (std::size_t i = 0; i < model.groups.size(); ++i) {
    if (keys[i].empty()) continue;
    if (counts[keys[i]] > 1)
      keys[i] += ":" + QCryptographicHash::hash(
                           QByteArray::fromStdString(model.groups[i].name),
                           QCryptographicHash::Sha256)
                           .toHex()
                           .toStdString();
    ++namedCounts[keys[i]];
  }

  auto previous = std::move(m_groupStyles);
  m_groupStyles.clear();
  m_styleByGroup.assign(model.groups.size(), -1);
  std::set<int> usedStyles;
  for (std::size_t i = 0; i < model.groups.size(); ++i) {
    auto &key         = keys[i];
    const auto &group = model.groups[i];
    if (key.empty()) continue;
    if (namedCounts[key] > 1) key += ":" + revision + ":" + std::to_string(i);
    const auto source = styleColor(group.color, group.opacity);
    auto old          = previous.find(key);
    int id            = -1;
    if (old != previous.end() && old->second.id < m_palette->getStyleCount() &&
        !usedStyles.count(old->second.id)) {
      id          = old->second.id;
      auto *style = m_palette->getStyle(id);
      if (!style->hasMainColor() || !m_palette->getStylePage(id)) {
        m_palette->setStyle(id, source);
      } else if (m_palette->getKeyframeCount(id) == 0) {
        // Refresh RGB and alpha independently. Without a previous source
        // alpha, keep the scene's existing palette value on the first load.
        const auto &before = old->second.sourceColor;
        const auto current = style->getMainColor();
        auto updated       = current;
        if (current.r == before.r && current.g == before.g &&
            current.b == before.b)
          updated = source;
        const bool followAlpha =
            old->second.hasSourceAlpha && current.m == before.m;
        updated.m = followAlpha ? source.m : current.m;
        if (updated != current) style->setMainColor(updated);
      }
    } else {
      id = m_palette->addStyle(source);
    }
    if (id < 0)
      continue;  // The palette's style limit leaves the source surface intact.
    if (!m_palette->getStylePage(id)) page->addStyle(id);
    const auto name = QString::fromStdString(group.name);
    m_palette->getStyle(id)->setName(
        name.isEmpty()
            ? QStringLiteral("Group %1").arg(qulonglong(i + 1)).toStdWString()
            : name.toStdWString());
    m_groupStyles.emplace(key, SurfaceStyle{id, source});
    m_styleByGroup[i] = id;
    usedStyles.insert(id);
  }

  // Hide orphaned bindings without recycling style IDs that undo commands
  // or the palette UI could still refer to.
  for (const auto &[key, binding] : previous) {
    if (usedStyles.count(binding.id) ||
        binding.id >= m_palette->getStyleCount())
      continue;
    if (auto *oldPage = m_palette->getStylePage(binding.id))
      oldPage->removeStyle(oldPage->search(binding.id));
  }
}

bool TXshAMLevel::updatePaletteColorsLocked() {
  if (!m_mesh) return false;
  const bool wasAnimated = bool(m_renderPalette);
  if (m_palette->isAnimated()) {
    m_renderPalette = m_palette->clone();
    // The clone can start at the UI's current frame with an edited style.
    // Reset its frame so the first render always evaluates the saved keys.
    m_renderPalette->setFrame(-1);
    return true;
  }
  m_renderPalette.reset();
  return updateRenderMeshLocked(*m_palette) || wasAnimated;
}

std::map<int, TPixel32> TXshAMLevel::paletteColorOverridesLocked(
    const TPalette &palette) const {
  std::map<int, TPixel32> overrides;
  auto resolve = [&](int id, const TPixel32 &source) {
    if (id >= palette.getStyleCount() || !palette.getStylePage(id)) return;
    const auto *style = palette.getStyle(id);
    if (!style->hasMainColor()) return;
    const auto color = style->getMainColor();
    if (color != source) overrides.emplace(id, color);
  };
  resolve(DefaultStyle, styleColor(DefaultSurface));
  for (const auto &[key, binding] : m_groupStyles)
    resolve(binding.id, binding.sourceColor);
  return overrides;
}

bool TXshAMLevel::updateRenderMeshLocked(const TPalette &palette) const {
  auto overrides = paletteColorOverridesLocked(palette);
  if (overrides == m_colorOverrides) return false;
  m_renderMesh     = meshWithColorsLocked(m_mesh, overrides);
  m_colorOverrides = std::move(overrides);
  return true;
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::meshWithColorsLocked(
    const std::shared_ptr<const otam::Mesh> &mesh,
    const std::map<int, TPixel32> &overrides) const {
  if (overrides.empty()) return mesh;
  auto colored = std::make_shared<otam::Mesh>(*mesh);
  for (auto &triangle : colored->triangles) {
    const int style = triangle.colorGroup < 0
                          ? DefaultStyle
                          : m_styleByGroup.at(triangle.colorGroup);
    auto color      = overrides.find(style);
    if (color != overrides.end()) {
      const auto p     = color->second;
      triangle.color   = {{p.r / 255.f, p.g / 255.f, p.b / 255.f}};
      triangle.opacity = p.m / 255.f;
    }
  }
  return colored;
}

void TXshAMLevel::sampleActionLocked(
    const std::shared_ptr<const otam::Action> &action, double seconds) const {
  // Cache one immutable pose and its geometry. A renderer can hold either
  // snapshot after the scene changes or this cache is replaced.
  seconds = std::min(seconds, action->duration);
  if (m_actionSample.action.lock() == action &&
      m_actionSample.seconds == seconds)
    return;
  ActionSample sample;
  sample.action  = action;
  sample.seconds = seconds;
  try {
    auto model = std::make_shared<otam::Model>(*m_editableModel);
    otam::applyAction(*action, *model, seconds);
    otam::updateSplineHooks(*model);
    sample.mesh = std::make_shared<otam::Mesh>(
        otam::previewMesh(*model, m_document->warnings));
    sample.model = std::move(model);
  } catch (const std::runtime_error &e) {
    sample.warning = std::string("A:M action skipped: ") + e.what();
  }
  m_actionSample = std::move(sample);
}

std::shared_ptr<const otam::Model> TXshAMLevel::actionModel(
    const std::shared_ptr<const otam::Action> &action, double seconds) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!m_editableModel || !action || action->channels.empty() || seconds < 0)
    return m_editableModel;
  sampleActionLocked(action, seconds);
  return m_actionSample.model ? m_actionSample.model : m_editableModel;
}

bool TXshAMLevel::updatePaletteColors() {
  std::lock_guard<std::mutex> lock(m_mutex);
  return updatePaletteColorsLocked();
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::renderMesh(int frame) const {
  return renderMesh(frame, {}, 0);
}

std::shared_ptr<const otam::Mesh> TXshAMLevel::renderMesh(
    int frame, const std::shared_ptr<const otam::Action> &action,
    double seconds, const std::vector<otam::PlasticBone> &bones,
    const std::shared_ptr<const otam::BoneAnimation> &animation,
    double boneFrame, AMLevelCagePose *cagePose) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_renderPalette && m_renderPalette->getFrame() != frame) {
    m_renderPalette->setFrame(frame);
    updateRenderMeshLocked(*m_renderPalette);
  }
  if (!m_editableModel) return m_renderMesh;

  const bool sampleAction = action && !action->channels.empty() && seconds >= 0;
  if (sampleAction) sampleActionLocked(action, seconds);
  const auto pose = sampleAction && m_actionSample.model ? m_actionSample.model
                                                         : m_editableModel;
  if (cagePose) {
    cagePose->rest         = m_editableModel;
    cagePose->actionPose   = pose;
    cagePose->animation    = animation;
    cagePose->plasticBones = bones;
    cagePose->boneFrame    = boneFrame;
    cagePose->paletteColors.clear();
    const auto storeColor = [&](int group, int style) {
      const auto color = m_colorOverrides.find(style);
      if (color != m_colorOverrides.end())
        cagePose->paletteColors.emplace(group, color->second);
    };
    if (!m_colorOverrides.empty()) {
      storeColor(-1, DefaultStyle);
      for (int i = 0; i < int(m_styleByGroup.size()); ++i)
        storeColor(i, m_styleByGroup[i]);
    }
  }
  if (animation || !bones.empty()) {
    const double poseFrame = animation ? boneFrame : 0;
    if (m_deformationSample.pose.lock() != pose ||
        m_deformationSample.plasticBones != bones ||
        m_deformationSample.animation != animation ||
        m_deformationSample.frame != poseFrame) {
      DeformationSample sample{pose, bones, animation, poseFrame, {}};
      auto posed = *pose;
      const bool nativeMoved =
          animation && otam::applyBoneAnimation(posed, *animation, poseFrame);
      const bool plasticMoved =
          otam::applyPlasticBones(*m_editableModel, posed, bones);
      if (nativeMoved || plasticMoved)
        sample.mesh = std::make_shared<otam::Mesh>(
            otam::previewMesh(posed, m_document->warnings));
      m_deformationSample = std::move(sample);
    }
    if (m_deformationSample.mesh) {
      auto mesh =
          meshWithColorsLocked(m_deformationSample.mesh, m_colorOverrides);
      if (!sampleAction || m_actionSample.warning.empty()) return mesh;
      auto fallback = std::make_shared<otam::Mesh>(*mesh);
      fallback->warnings.push_back(m_actionSample.warning);
      return fallback;
    }
  }

  if (!sampleAction) return m_renderMesh;
  if (!m_actionSample.mesh) {
    auto fallback = std::make_shared<otam::Mesh>(*m_renderMesh);
    fallback->warnings.push_back(m_actionSample.warning);
    return fallback;
  }
  return meshWithColorsLocked(m_actionSample.mesh, m_colorOverrides);
}

std::map<int, TPixel32> TXshAMLevel::sourceStyleColors() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::map<int, TPixel32> colors{{DefaultStyle, styleColor(DefaultSurface)}};
  for (const auto &[key, binding] : m_groupStyles)
    colors.emplace(binding.id, binding.sourceColor);
  return colors;
}
