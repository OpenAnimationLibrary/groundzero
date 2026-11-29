#pragma once

#include "automation.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace GroundzeroAutomation {

// The native libraryItem sidecar (LibraryCmd::readItemInfo, ItemInfo) as the
// worker reads and writes it. Folders of earlier revisions are kept in
// supersededLevelFolder elements, which native readers skip.
struct LibrarySidecar final {
  QString id, kind, sourceScene, levelFolder;
  qint64 revision = 0;
  QStringList superseded;
};

// Strict reading of sidecar bytes: no DTD, each known element at most once,
// a 1-256 character id without controls, a revision of 1-2000000000, a known
// kind and safe folder names. Unknown elements are skipped.
bool parseLibrarySidecar(const QByteArray& bytes, LibrarySidecar& sidecar);

// The sidecar bytes the native writer produces (QXmlStreamWriter, automatic
// formatting), with one supersededLevelFolder element per earlier folder.
QByteArray librarySidecarBytes(const LibrarySidecar& sidecar);

// Whether bytes are a PNG of 1-1024 pixels per side, at most 1 MiB: what
// library.list counts as a present template icon.
bool libraryIconAdmissible(const QByteArray& bytes);

// library.inspect of {kind, name}: identity, the template's or pose set's
// file revision, every dependency file with its revision, and the
// dependency digest that pins an insertion.
QJsonObject inspectLibraryItem(Context& context, const QJsonObject& params);

}  // namespace GroundzeroAutomation
