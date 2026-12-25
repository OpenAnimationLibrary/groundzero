#include "toonz/vectoraction.h"
#include "vectoractionslots.h"
#include "vectoractionmix.h"

#include "texception.h"
#include "tstroke.h"
#include "toutputproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/sceneproperties.h"
#include "toonz/txsheet.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMutexLocker>
#include <QSet>

#include <cmath>
#include <memory>

namespace {

constexpr double MaxOffset = 1e9;
constexpr double MaxTime   = 3e9;

bool validTime(double time) {
  return std::isfinite(time) && time >= 0 && time <= MaxTime;
}

double canonicalTime(double time) { return std::round(time * 1e9) / 1e9; }

[[noreturn]] void invalidAction() {
  throw TException("Invalid or unsupported vector Action file.");
}

bool validOffset(const TPointD &offset) {
  return std::isfinite(offset.x) && std::isfinite(offset.y) &&
         std::abs(offset.x) <= MaxOffset && std::abs(offset.y) <= MaxOffset;
}

int readInteger(const QJsonValue &value, int minimum, int maximum) {
  if (!value.isDouble()) invalidAction();
  const double number = value.toDouble();
  if (!std::isfinite(number) || number < minimum || number > maximum ||
      std::trunc(number) != number)
    invalidAction();
  return int(number);
}

double frameRate(const TXsheet *xsheet) {
  const auto *scene = xsheet ? xsheet->getScene() : nullptr;
  const double fps =
      scene ? scene->getProperties()->getOutputProperties()->getFrameRate()
            : 24.0;
  return std::isfinite(fps) && fps > 0 ? fps : 24.0;
}

int pointCount(const TStroke &stroke) {
  return stroke.getControlPointCount() * (stroke.isSelfLoop() ? -1 : 1);
}

bool validPoint(const VectorAction &action, VectorAction::Point point) {
  const auto [stroke, index] = point;
  if (stroke < 0 || stroke >= int(action.topology.size()) || index < 0)
    return false;
  const int count = action.topology[stroke];
  // A closed stroke stores its first point again at the end.
  if (!count || count < -VectorAction::MaxBytes ||
      count > VectorAction::MaxBytes)
    return false;
  return index < (count < 0 ? -count - 1 : count);
}

std::size_t keyCount(const VectorAction &action) {
  std::size_t count = 0;
  for (const auto &[point, keys] : action.channels) {
    count += keys.size();
    if (count > VectorAction::MaxKeys) invalidAction();
  }
  return count;
}

void validateAction(const VectorAction &action) {
  if (action.topology.size() > VectorAction::MaxStrokes ||
      action.channels.size() > VectorAction::MaxKeys)
    invalidAction();
  for (int count : action.topology)
    if (!count || count < -VectorAction::MaxBytes ||
        count > VectorAction::MaxBytes)
      invalidAction();
  keyCount(action);
  for (const auto &[point, keys] : action.channels) {
    if (!validPoint(action, point) || keys.empty()) invalidAction();
    double previousTime = -1;
    for (const auto &[time, offset] : keys) {
      if (!validTime(time) || !validOffset(offset)) invalidAction();
      const double rounded = canonicalTime(time);
      if (rounded == previousTime) invalidAction();
      previousTime = rounded;
    }
  }
}

// Called under the image mutex. Use fixed byte order and exact coordinates.
// A changed prefix must never be accepted just because point counts agree.
QByteArray prefixDigest(const TVectorImageP &image, size_t count) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QSet<QByteArray> originals;
  const bool extended = image->getStrokeCount() > count;
  for (UINT i = 0; i < image->getStrokeCount(); ++i) {
    QByteArray buffer;
    QDataStream stream(&buffer, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_5_0);
    const auto &stroke = *image->getStroke(i);
    stream << qint32(pointCount(stroke));
    for (int j = 0; j < stroke.getControlPointCount(); ++j) {
      const auto p = stroke.getControlPoint(j);
      stream << double(p.x) << double(p.y) << double(p.thick);
    }
    if (stream.status() != QDataStream::Ok) return {};
    if (extended) {
      const auto key =
          QCryptographicHash::hash(buffer, QCryptographicHash::Sha256);
      if (i < count)
        originals.insert(key);
      else if (originals.contains(key))
        return {};  // An identical insertion could have displaced an original.
    }
    if (i < count) hash.addData(buffer);
  }
  return hash.result();
}

bool matchesTopology(const VectorAction &action, const TVectorImageP &image) {
  const auto count = action.topology.size();
  if (image->getStrokeCount() < count) return false;
  for (size_t i = 0; i < count; ++i)
    if (pointCount(*image->getStroke(i)) != action.topology[i]) return false;
  if (image->getStrokeCount() == count) return true;
  return count && !action.sourceDigest.isEmpty() &&
         prefixDigest(image, count) == action.sourceDigest;
}

// Caller holds the drawing mutex. Never substitute an index for a lost UUID.
std::vector<int> resolve(const VectorAction &action,
                         const TVectorImageP &image) {
  std::vector<int> indices(action.topology.size(), -1);
  if (action.strokeIds.empty()) {
    if (!matchesTopology(action, image)) return {};
    for (size_t i = 0; i < indices.size(); ++i) indices[i] = int(i);
    return indices;
  }
  return vector_action_detail::resolveSlots(
      action.strokeIds, action.topology, image->getStrokeCount(),
      [&](unsigned i) { return image->getStroke(i)->actionId(); },
      [&](int i) { return pointCount(*image->getStroke(i)); });
}

}  // namespace

VectorAction VectorAction::forDrawing(const TVectorImageP &image,
                                      bool assignIds) {
  VectorAction action;
  if (!image) return action;
  QMutexLocker lock(image->getMutex());
  if (image->getStrokeCount() > MaxStrokes) invalidAction();
  QSet<QUuid> seen;
  for (UINT i = 0; i < image->getStrokeCount(); ++i) {
    auto *stroke = image->getStroke(i);
    action.topology.push_back(pointCount(*stroke));
    if (!assignIds) continue;
    const auto id =
        stroke->actionId().isNull() ? QUuid::createUuid() : stroke->actionId();
    if (seen.contains(id))
      throw TException("Duplicate vector stroke identity.");
    seen.insert(id);
    action.strokeIds.push_back(id);
  }
  for (size_t i = 0; i < action.strokeIds.size(); ++i)
    image->getStroke(i)->setActionId(action.strokeIds[i]);
  action.sourceDigest = prefixDigest(image, action.topology.size());
  validateAction(action);
  return action;
}

std::vector<int> VectorAction::strokeIndices(const TVectorImageP &image) const {
  if (!image) return {};
  QMutexLocker lock(image->getMutex());
  return resolve(*this, image);
}

bool VectorAction::matches(const TVectorImageP &image) const {
  return !strokeIndices(image).empty();
}

QByteArray VectorAction::write() const {
  validateAction(*this);
  QJsonArray strokes, tracks;
  for (int count : topology) strokes.append(count);
  for (const auto &[point, keys] : channels) {
    QJsonArray entries;
    for (const auto &[time, offset] : keys)
      entries.append(QJsonArray{canonicalTime(time), offset.x, offset.y});
    tracks.append(QJsonArray{point.first, point.second, entries});
  }
  QJsonObject object{{"format", "OT3D Vector Action"},
                     {"version", 1},
                     {"strokes", strokes},
                     {"tracks", tracks}};
  if (!strokeIds.empty()) {
    if (strokeIds.size() != topology.size()) invalidAction();
    QJsonArray ids;
    for (const auto &id : strokeIds) ids.append(id.toString());
    object.insert("version", 2);
    object.insert("strokeIds", ids);
  }
  if (!sourceDigest.isEmpty())
    object.insert("sourceDigest", QString::fromLatin1(sourceDigest.toHex()));
  const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
  if (bytes.size() > MaxBytes)
    throw TException("Vector Action exceeds the file size limit.");
  return bytes;
}

VectorAction VectorAction::read(const QByteArray &bytes) {
  if (bytes.size() > MaxBytes) invalidAction();
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(bytes, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    invalidAction();
  const auto object  = document.object();
  const auto strokes = object.value("strokes");
  const auto tracks  = object.value("tracks");
  const auto version = object.value("version").toInt();
  if (object.value("format") != QJsonValue("OT3D Vector Action") ||
      (version != 1 && version != 2) || !strokes.isArray() || !tracks.isArray())
    invalidAction();

  VectorAction action;
  if (object.contains("sourceDigest")) {
    const auto hex = object.value("sourceDigest").toString().toLatin1();
    if (hex.size() != 64) invalidAction();
    action.sourceDigest = QByteArray::fromHex(hex);
    if (action.sourceDigest.toHex() != hex) invalidAction();
  }
  const auto strokeArray = strokes.toArray();
  const auto trackArray  = tracks.toArray();
  if (strokeArray.size() > MaxStrokes || trackArray.size() > MaxKeys)
    invalidAction();
  action.topology.reserve(strokeArray.size());
  for (const auto value : strokeArray) {
    const int count = readInteger(value, -MaxBytes, MaxBytes);
    if (!count) invalidAction();
    action.topology.push_back(count);
  }
  if (version == 2) {
    const auto ids = object.value("strokeIds").toArray();
    if (ids.isEmpty() || ids.size() != strokes.toArray().size())
      invalidAction();
    QSet<QUuid> seen;
    for (const auto value : ids) {
      const QUuid id(value.toString());
      if (id.isNull() || seen.contains(id)) invalidAction();
      seen.insert(id);
      action.strokeIds.push_back(id);
    }
  } else if (object.contains("strokeIds")) {
    invalidAction();
  }
  std::size_t totalKeys = 0;
  for (const auto value : trackArray) {
    const auto track = value.toArray();
    if (track.size() != 3 || !track.at(2).isArray()) invalidAction();
    const Point point(readInteger(track.at(0), 0, MaxStrokes - 1),
                      readInteger(track.at(1), 0, MaxBytes - 1));
    if (!validPoint(action, point)) invalidAction();
    const auto entries = track.at(2).toArray();
    totalKeys += entries.size();
    if (totalKeys > MaxKeys || action.channels.count(point)) invalidAction();
    Keys keys;
    for (const auto entry : entries) {
      const auto key = entry.toArray();
      if (key.size() != 3 || !key.at(0).isDouble() || !key.at(1).isDouble() ||
          !key.at(2).isDouble())
        invalidAction();
      const double time = key.at(0).toDouble();
      const TPointD offset(key.at(1).toDouble(), key.at(2).toDouble());
      if (!validTime(time) || !validOffset(offset) ||
          !keys.emplace(canonicalTime(time), offset).second)
        invalidAction();
    }
    if (keys.empty() || !action.channels.emplace(point, std::move(keys)).second)
      invalidAction();
  }
  return action;
}

TPointD VectorAction::sample(Point point, double seconds) const {
  if (!validTime(seconds)) return {};
  const auto channel = channels.find(point);
  if (channel == channels.end() || channel->second.empty()) return {};
  const auto &keys = channel->second;
  const auto next  = keys.lower_bound(seconds);
  if (next == keys.begin()) return next->second;
  const auto previous = std::prev(next);
  if (next == keys.end()) return previous->second;
  const double t =
      (seconds - previous->first) / (next->first - previous->first);
  return previous->second * (1 - t) + next->second * t;
}

void VectorAction::setKeys(double seconds, const Offsets &offsets) {
  validateAction(*this);
  if (!validTime(seconds)) invalidAction();
  seconds               = canonicalTime(seconds);
  std::size_t totalKeys = keyCount(*this);
  for (const auto &[point, offset] : offsets) {
    if (!validPoint(*this, point) || !validOffset(offset)) invalidAction();
    const auto channel = channels.find(point);
    if (channel == channels.end())
      totalKeys += seconds > 0 ? 2 : 1;
    else if (!channel->second.count(seconds))
      ++totalKeys;
    if (totalKeys > MaxKeys) invalidAction();
  }
  for (const auto &[point, offset] : offsets) {
    auto &keys = channels[point];
    if (keys.empty() && seconds > 0) keys.emplace(0, TPointD());
    keys[seconds] = offset;
  }
}

void VectorAction::replaceKeys(Point point, Keys keys) {
  validateAction(*this);
  if (!validPoint(*this, point)) invalidAction();
  if (keys.size() > MaxKeys) invalidAction();
  Keys canonicalKeys;
  for (const auto &[time, offset] : keys) {
    if (!validTime(time) || !validOffset(offset) ||
        !canonicalKeys.emplace(canonicalTime(time), offset).second)
      invalidAction();
  }
  const auto previous = channels.find(point);
  if (keyCount(*this) -
          (previous == channels.end() ? 0 : previous->second.size()) +
          canonicalKeys.size() >
      MaxKeys)
    invalidAction();
  if (keys.empty())
    channels.erase(point);
  else
    channels[point] = std::move(canonicalKeys);
}

double vectorActionTime(const TXsheet *xsheet, int startRow, double frame) {
  // Round to nanoseconds so revisiting a key lands on its stored time.
  return canonicalTime((frame - startRow) / frameRate(xsheet));
}

double vectorActionFrame(const TXsheet *xsheet, int startRow, double seconds) {
  return startRow + seconds * frameRate(xsheet);
}

namespace {

// Call with the source locked. Validate every offset before changing a clone;
// malformed ordinals must never reach TVectorImage::getStroke/getControlPoint.
bool offsetsFitDrawing(const TVectorImageP &image,
                       const VectorAction::Offsets &offsets) {
  if (offsets.size() > VectorAction::MaxKeys) return false;
  for (const auto &[point, offset] : offsets) {
    const auto [stroke, index] = point;
    if (stroke < 0 || stroke >= int(image->getStrokeCount()) || index < 0 ||
        !validOffset(offset))
      return false;
    const auto *curve = image->getStroke(stroke);
    const int count =
        curve->getControlPointCount() - (curve->isSelfLoop() ? 1 : 0);
    if (index >= count) return false;
    const TPointD position =
        static_cast<TPointD>(curve->getControlPoint(index)) + offset;
    if (!std::isfinite(position.x) || !std::isfinite(position.y)) return false;
  }
  return true;
}

TVectorImageP deformDrawing(TVectorImageP result,
                            const VectorAction::Offsets &offsets) {
  result->findRegions();
  std::vector<int> changed;
  std::vector<TStroke *> oldStrokes;
  std::vector<std::unique_ptr<TStroke>> oldCopies;
  for (const auto &[point, offset] : offsets) {
    const auto [stroke, index] = point;
    auto *curve                = result->getStroke(stroke);
    if (changed.empty() || changed.back() != stroke) {
      changed.push_back(stroke);
      oldCopies.push_back(std::make_unique<TStroke>(*curve));
      oldStrokes.push_back(oldCopies.back().get());
    }
    const TPointD position =
        static_cast<TPointD>(curve->getControlPoint(index)) + offset;
    // The TPointD overload preserves each control point's native thickness.
    // The clone retains outline options (opacity/profile) and VIStroke masks.
    curve->setControlPoint(index, position);
    if (index == 0 && curve->isSelfLoop())
      curve->setControlPoint(curve->getControlPointCount() - 1, position);
  }
  result->notifyChangedStrokes(changed, oldStrokes, false);
  return result;
}

}  // namespace

TVectorImageP VectorAction::poseStack(const TVectorImageP &image,
                                      const std::vector<TimedAction> &actions) {
  if (!image) return image;
  Offsets offsets;
  TVectorImageP copy;
  {
    // Resolve and clone under one lock so an edit cannot move a target
    // between reading its UUID and applying the accumulated offset.
    QMutexLocker lock(image->getMutex());
    for (const auto &[action, seconds] : actions) {
      if (!action || !validTime(seconds) || action->channels.empty() ||
          action->channels.size() > MaxKeys) continue;
      vector_action_detail::addChannels(
          action->channels, resolve(*action, image), seconds,
          [actionPtr = action](Point point, double t) {
            return actionPtr->sample(point, t);
          },
          offsets);
    }
    if (offsets.empty() || !offsetsFitDrawing(image, offsets)) return image;
    copy = image->clone();
  }
  return deformDrawing(copy, offsets);
}

TVectorImageP VectorAction::pose(const TVectorImageP &image,
                                 double seconds) const {
  return poseStack(image, {{this, seconds}});
}

TVectorImageP offsetVectorDrawing(const TVectorImageP &image,
                                  const VectorAction::Offsets &offsets) {
  if (!image || offsets.empty()) return image;
  TVectorImageP copy;
  {
    QMutexLocker lock(image->getMutex());
    if (!offsetsFitDrawing(image, offsets)) return image;
    copy = image->clone();
  }
  return deformDrawing(copy, offsets);
}
