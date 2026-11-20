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
// The live domains' descriptors (W4 item 5 seam). The provider runs without
// the GUI, so the editor, the connector and the protocol tests see one catalog;
// it is set once during static initialization (automation_live_domains.cpp).
using DomainCatalog = const QJsonArray& (*)();
void setDomainCatalog(DomainCatalog catalog);
// R-T2: the live identity, epoch, operation and fingerprint properties every
// live write adds to its projected detached input.
QJsonObject liveWriteProperties();
QJsonObject capabilities(const QString& mode);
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
