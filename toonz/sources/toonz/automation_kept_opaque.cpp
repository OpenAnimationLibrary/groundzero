#include "automation_kept_opaque.h"

#include "tstream.h"
#include "toonz/toonzscene.h"

#include <QCryptographicHash>

namespace GroundzeroAutomation {
namespace {

QJsonObject keptItem(const QString& kind, const QString& name,
                     const QString& keptIn, const QJsonValue& bytes) {
  return {{"kind", kind},
          {"name", name.left(512)},
          {"kept_in", keptIn},
          {"bytes", bytes}};
}

}  // namespace

QJsonArray keptOpaqueSceneTags(const ToonzScene& scene) {
  QJsonArray items;
  for (const TIStream::VerbatimTag& tag : scene.getOpaqueSceneTags())
    items.append(keptItem("scene_tag", QString::fromStdString(tag.name),
                          "scene", double(tag.content.size())));
  return items;
}

QJsonArray keptOpaqueNestedTags(const ToonzScene& scene,
                                const QString& keptIn) {
  QJsonArray items;
  for (const std::string& path : scene.getSkippedNestedTags())
    items.append(keptItem("nested_tag", QString::fromStdString(path), keptIn,
                          QJsonValue()));
  return items;
}

QJsonArray keptOpaqueItems(const Document& document) {
  QJsonArray items = keptOpaqueSceneTags(*document.scene);
  const QJsonArray nested =
      document.readOnly
          ? keptOpaqueNestedTags(*document.scene, "source_file")
          : document.provenance.value("kept_opaque").toArray();
  for (const QJsonValue& item : nested) items.append(item);
  return items;
}

QString opaqueSceneDigest(const ToonzScene& scene) {
  const auto& tags = scene.getOpaqueSceneTags();
  if (tags.empty()) return QString();
  QCryptographicHash hash(QCryptographicHash::Sha256);
  const auto feed = [&hash](const std::string& text) {
    const QByteArray size = QByteArray::number(qulonglong(text.size())) + ':';
    hash.addData(size);
    hash.addData(text.data(), int(text.size()));
  };
  for (const TIStream::VerbatimTag& tag : tags) {
    feed(tag.name);
    for (const auto& attribute : tag.attributes) {
      feed(attribute.first);
      feed(attribute.second);
    }
    feed(tag.selfClosing ? "/" : tag.content);
  }
  return QString::fromLatin1(hash.result().toHex());
}

}  // namespace GroundzeroAutomation
