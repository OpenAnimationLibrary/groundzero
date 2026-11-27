#include "automation_kept_opaque.h"

#include "automation_import.h"
#include "automation_package.h"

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

constexpr int MaxLeftNodes = 512;

enum class Node { Level, Column, Effect, SceneData };

// The loss kinds of the import plan whose items the import removes from the
// editable scene, so that only the source copy still holds them.
struct LeftKind {
  const char* loss;
  Node node;
};

constexpr LeftKind LeftKinds[]{{"sub_xsheet", Node::Level},
                               {"level_not_admitted", Node::Level},
                               {"level_load_failed", Node::Level},
                               {"empty_level", Node::Level},
                               {"column_not_admitted", Node::Column},
                               {"fx_not_admitted", Node::Effect},
                               {"unrecognized_scene_tag", Node::SceneData}};

const char* nodeName(Node node) {
  switch (node) {
  case Node::Level:
    return "level";
  case Node::Column:
    return "column";
  case Node::Effect:
    return "effect";
  case Node::SceneData:
    return "scene_tag";
  }
  return "";
}

const QString& handleOf(Node node, const ImportItem& item) {
  static const QString none;
  switch (node) {
  case Node::Level:
    return item.levelId;
  case Node::Column:
    return item.columnId;
  case Node::Effect:
    return item.fxId;
  case Node::SceneData:
    return none;
  }
  return none;
}

QJsonValue optionalText(const QString& text, int maximum) {
  return text.isEmpty() ? QJsonValue() : QJsonValue(text.left(maximum));
}

QJsonObject leftItem(const LeftKind& kind, const ImportItem& item) {
  return {{"node", nodeName(kind.node)},
          {"id", optionalText(handleOf(kind.node, item), 128)},
          {"name", optionalText(item.name, 128)},
          {"loss", kind.loss},
          {"detail", optionalText(item.detail, 256)}};
}

QJsonObject recovery() {
  return {{"source_copy", packageSourceScenePath()},
          {"open_in_editor",
           "Open the source copy, the package's own file at source_copy, in "
           "the OpenToonz editor: it is the original scene file byte for "
           "byte and holds every listed node."},
          {"reimport",
           "Or import the original scene again once the node can be admitted "
           "(a release whose editable profile holds the effect or column "
           "type, or the missing file restored): scene.import_plan then no "
           "longer lists it."}};
}

}  // namespace

QJsonObject leftInSourceCopy(const ImportPlan& plan) {
  QJsonArray items;
  int count = 0;
  for (const LeftKind& kind : LeftKinds) {
    const auto found = plan.losses.find(kind.loss);
    if (found == plan.losses.end()) continue;
    for (const ImportItem& item : found->second.items) {
      ++count;
      if (items.size() < MaxLeftNodes) items.append(leftItem(kind, item));
    }
  }
  return {{"count", count},
          {"truncated", count > items.size()},
          {"items", items},
          {"recover", recovery()}};
}

QJsonValue leftInSourceCopyOf(const Document& document) {
  const QJsonValue recorded = document.provenance.value("left_in_source_copy");
  return recorded.isObject() ? recorded : QJsonValue();
}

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
