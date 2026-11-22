#include "automation_intake_snapshot.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QVector>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxLabelCharacters = 255;
constexpr int MaxListedEntries   = 16384;
constexpr int MaxMemberName      = 255;

[[noreturn]] void refuse(const QString& message, const QString& reason,
                         QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_asset", message, details);
}

bool hasControl(const QString& text) {
  for (const QChar character : text)
    if (character.unicode() < 0x20 || character.unicode() == 0x7f ||
        (character.unicode() >= 0x80 && character.unicode() <= 0x9f))
      return true;
  return false;
}

QByteArray manifestBytes(const QString& directory) {
  QFile file;
  const OpenResult opened =
      openApprovedFile(file, directory + "/manifest.json");
  if (opened == OpenResult::NotRegular)
    refuse("manifest.json of the snapshot is not a regular file.",
           "manifest_not_regular");
  if (opened != OpenResult::Opened)
    throw Error("not_found", "The snapshot folder has no readable manifest.json.",
                {{"reason", "manifest_missing"}});
  if (file.size() > MaxSnapshotManifestBytes)
    throw Error("resource_limit", "manifest.json is larger than 16 MiB.",
                {{"limit", "manifest_bytes"},
                 {"maximum", double(MaxSnapshotManifestBytes)}});
  const QByteArray bytes = file.read(MaxSnapshotManifestBytes + 1);
  if (file.error() != QFileDevice::NoError)
    throw Error("io_error", "Cannot read manifest.json of the snapshot.");
  if (bytes.size() > MaxSnapshotManifestBytes)
    throw Error("resource_limit", "manifest.json is larger than 16 MiB.",
                {{"limit", "manifest_bytes"},
                 {"maximum", double(MaxSnapshotManifestBytes)}});
  return bytes;
}

bool wholeNumber(const QJsonValue& value, int expected) {
  return value.isDouble() && value.toDouble() == double(expected);
}

QString checkedGeneration(const QJsonObject& object) {
  const QJsonValue value = object.value("generation");
  static const QRegularExpression pattern("^import-[A-Za-z0-9]+$");
  if (!value.isString() || !pattern.match(value.toString()).hasMatch() ||
      value.toString().size() > 128)
    refuse("The manifest names no valid generation folder.",
           "manifest_generation");
  return value.toString();
}

SnapshotMember checkedMember(const QJsonValue& value, int index,
                             QSet<QString>& seen) {
  const QJsonObject item = value.toObject();
  const QJsonValue file  = item.value("file");
  const QJsonValue label = item.value("label");
  const QJsonObject where{{"index", index}};
  if (!value.isObject() || !file.isString() ||
      !safeSnapshotMemberPath(file.toString()))
    refuse("A manifest item names no safe member path.", "manifest_item_path",
           where);
  if (!label.isUndefined() && !label.isString())
    refuse("A manifest item's label is not text.", "manifest_item_label",
           where);
  const QString text = label.toString();
  if (text.size() > MaxLabelCharacters || hasControl(text))
    refuse("A manifest item's label is too long or holds control characters.",
           "manifest_item_label", where);
  const QString key = file.toString().toLower();
  if (seen.contains(key))
    refuse("The manifest lists a member twice.", "manifest_item_repeated",
           {{"index", index}, {"name", file.toString().left(255)}});
  seen.insert(key);
  return {file.toString(), text};
}

}  // namespace

bool safeSnapshotMemberPath(const QString& file) {
  if (file == "overview.png") return true;
  if (!file.startsWith("images/")) return false;
  const QString name = file.mid(7);
  return !name.isEmpty() && name.size() <= MaxMemberName && name != "." &&
         name != ".." && !name.contains('/') && !name.contains('\\') &&
         !hasControl(name) && name.endsWith(".png", Qt::CaseInsensitive);
}

SnapshotManifest readSnapshotManifest(const QString& directory) {
  const QByteArray bytes = manifestBytes(directory);
  QJsonParseError parsed{};
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &parsed);
  if (parsed.error != QJsonParseError::NoError || !document.isObject())
    refuse("manifest.json is not a JSON object.", "manifest_json");
  const QJsonObject object = document.object();
  if (!object.value("version").isDouble())
    refuse("The manifest has no version.", "manifest_version");
  if (!wholeNumber(object.value("version"), 1))
    throw Error("unsupported_format", "Only snapshot manifest version 1 is read.",
                {{"reason", "manifest_version"}});
  SnapshotManifest manifest;
  manifest.generation = checkedGeneration(object);
  const QJsonValue images = object.value("includeImages");
  if (!images.isUndefined() && !images.isBool())
    refuse("includeImages is not true or false.", "manifest_include_images");
  manifest.includeImages = images.toBool(false);
  const QJsonValue items = object.value("items");
  if (!items.isArray() || items.toArray().isEmpty())
    refuse("The manifest lists no items.", "manifest_items");
  if (items.toArray().size() > MaxSnapshotMembers)
    throw Error("resource_limit", "A snapshot lists at most 4096 members.",
                {{"limit", "snapshot_members"},
                 {"maximum", MaxSnapshotMembers},
                 {"count", int(items.toArray().size())}});
  QSet<QString> seen;
  int index = 0;
  for (const QJsonValue& value : items.toArray())
    manifest.members.append(checkedMember(value, index++, seen));
  if (manifest.members.first().file != "overview.png")
    refuse("The manifest has no board overview first.", "manifest_overview");
  for (int position = 1; position < manifest.members.size(); ++position)
    if (manifest.members[position].file == "overview.png")
      refuse("The board overview is listed twice.", "manifest_item_repeated",
             {{"index", position}});
  manifest.sha256 = QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
  return manifest;
}

namespace {

SnapshotManifest stableManifest(Context& context, const QString& directory) {
  // Test-only write fault: the manifest never holds still.
  const bool moving = context.writeFaultArmed("intake:manifest_moving");
  for (int attempt = 0; attempt < 2; ++attempt) {
    const SnapshotManifest first  = readSnapshotManifest(directory);
    const SnapshotManifest second = readSnapshotManifest(directory);
    if (!moving && first.sha256 == second.sha256) return first;
  }
  throw Error("revision_conflict",
              "The snapshot's manifest changed while it was read.",
              {{"reason", "manifest_moving"}});
}

void addEntries(const QString& directory, const QString& prefix,
                SnapshotListing& listing) {
  QVector<EntryInfo> entries;
  const ListResult listed =
      listApprovedDirectory(directory, entries, MaxListedEntries);
  if (listed == ListResult::TooMany)
    throw Error("resource_limit", "A snapshot folder holds too many entries.",
                {{"limit", "directory_entries"}, {"maximum", MaxListedEntries}});
  if (listed == ListResult::Failed) {
    if (prefix.isEmpty())
      throw Error("not_found", "The snapshot's generation folder is absent.",
                  {{"reason", "generation_missing"}});
    return;
  }
  for (const EntryInfo& entry : entries)
    listing.entries.insert(prefix + entry.fileName(), entry);
}

}  // namespace

SnapshotListing listSnapshot(Context& context, const QString& directory) {
  SnapshotListing listing;
  listing.manifest = stableManifest(context, directory);
  listing.generationDirectory = context.resolvePath(
      directory + '/' + listing.manifest.generation, false);
  addEntries(listing.generationDirectory, QString(), listing);
  if (listing.manifest.includeImages)
    addEntries(
        context.resolvePath(listing.generationDirectory + "/images", false),
        "images/", listing);
  return listing;
}

}  // namespace GroundzeroAutomation
