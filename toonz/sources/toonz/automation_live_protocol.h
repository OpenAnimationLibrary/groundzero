#pragma once

#include "automation_live.h"

namespace GroundzeroAutomation {
namespace Live {

constexpr int maximumRequestBytes  = 64 * 1024;
constexpr int maximumResponseBytes = 1024 * 1024;
constexpr int maximumReceiptBytes  = 4096;
// Each side supports exactly this bridge label; there is no negotiation.
constexpr char liveProtocol[] = "groundzero-live-v2";

// Parse one complete UTF-8 JSON object, rejecting duplicate keys and depth >16.
QJsonObject parseMessage(const QByteArray& bytes, int maximumBytes);
// Throw invalid_params when any object in a parsed JSON text repeats a key.
// The caller has already parsed `bytes` as valid JSON.
void rejectDuplicateKeys(const QByteArray& bytes);
// Encode one object with the four-byte unsigned big-endian length prefix.
QByteArray frameMessage(const QJsonObject& value, int maximumBytes);
void validateRequest(const QJsonObject& request);
void validateParams(const QString& method, const QJsonObject& params);
bool isWrite(const QString& method);
// The live domains' descriptors (the domain seam): set once before the
// catalog is built; their names join the catalog after the core's tools.
using DomainCatalog = const QJsonArray& (*)();
// `fileCatalog` holds the domain tools listed only when a folder is granted.
void setDomainCatalog(DomainCatalog catalog, DomainCatalog fileCatalog);
// R-T2: the live identity, epoch, operation and fingerprint properties every
// live write adds to its projected detached input.
QJsonObject liveWriteProperties();
// The tools the core itself lists (with fileTools: when a folder is granted)
// and the registered domain tools: together exactly the advertised catalog.
QStringList coreToolNames(bool fileTools);
QStringList domainToolNames(bool fileTools = false);
// Tools that read or write files inside granted roots (R-F1).
bool isFileTool(const QString& method);
// The live FX domain's descriptors (run by automation_live_fx.cpp), which
// automation_live_domains.cpp registers with the other domains'.
QJsonArray fxOperations();
// The live intake domain's descriptors (run by automation_live_intake.cpp):
// the level settings tool, and the import listed only with a granted folder.
QJsonArray intakeOperations();
QJsonArray intakeFileOperations();
// The live recovery tools (run by automation_live_recovery.cpp), registered
// with the other domains' in automation_live_domains.cpp.
QJsonArray liveRecoveryOperations();
QJsonObject capabilities(const QString& mode, bool fileTools = false);
QJsonObject liveError(const Error& error);
// The bridge label and build identity this process presents to its peer.
QJsonObject liveIdentity();
// The editor's one error frame for an authentication message from another
// bridge label or build, or an empty object. The token is not examined.
QJsonObject handshakeMismatch(const QJsonObject& authentication);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationLiveProtocolTests();
void runAutomationLiveRaceTests();
#endif

}  // namespace Live
}  // namespace GroundzeroAutomation
