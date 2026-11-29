#pragma once

// The files a live document depends on (AM-LC-1-4): one SHA-256 cache, keyed
// by canonical path and valid only for the size and modification time the
// digest was computed at. live.inspect only reads it; the hashes are computed
// where the work already reads the file (open's private read, save) or on
// request by live.document.hash, off the application thread.

#include "automation_live.h"

#include <QJsonObject>
#include <QList>
#include <QString>

namespace GroundzeroAutomation {
namespace Live {

constexpr qint64 MaxHashedBytes  = 64 * 1024 * 1024;
constexpr int MaxHashedFiles     = 16;
constexpr int HashDeadlineMs     = 1000;

struct FileStamp final {
  bool exists     = false;
  qint64 size     = -1;
  qint64 modified = 0;  // ms since the epoch
};

FileStamp fileStamp(const QString& path);
// The cached digest when it is still valid for the file's stamp, else empty.
QString cachedSha256(const QString& path);
// Hash a file of at most MaxHashedBytes and cache the digest; empty when the
// file is larger or unreadable.
QString computeSha256(const QString& path);
// R-F1: the canonical regular file a root label and relative path name,
// inside that root; throws permission_denied or invalid_params.
QString grantedFile(const QList<LiveRoot>& roots, const QString& label,
                    const QString& relative);
// live.document.hash: digests of up to 16 named files inside granted roots,
// within HashDeadlineMs. Thread-safe; never runs on the application thread.
QJsonObject hashFiles(const QList<LiveRoot>& roots, const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
