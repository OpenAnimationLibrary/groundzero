#pragma once

#include "automation_live_security.h"

namespace GroundzeroAutomation {
namespace Live {
namespace SecurityDetail {

constexpr int maximumSessionBytes = 4096;

// Holds opened ancestor directories while validating and using a grant.
class PrivateFiles {
 public:
  virtual ~PrivateFiles() = default;
  virtual QString directory() const = 0;
  virtual QByteArray read() = 0;
  virtual void publish(const QByteArray& bytes) = 0;
  // Replace the published grant's bytes in place (token rotation).
  virtual void rewrite(const QByteArray& bytes)             = 0;
  virtual qintptr listenDescriptor(const QString& endpoint) = 0;
  virtual qintptr acceptDescriptor() = 0;
  virtual void captureSocket(const QString& endpoint) = 0;
  virtual void verifySocket(const QString& endpoint) const = 0;
  virtual bool revoke() noexcept = 0;
};

std::unique_ptr<PrivateFiles> openPrivateFiles(const QString& path,
                                               bool create);
QByteArray randomBytes(int count);
void verifyPeer(qintptr descriptor, bool client);
// The peer process of an accepted connection, or 0 when the platform cannot
// tell; display only, never authority.
qint64 peerProcessId(qintptr descriptor);
// "name < parent < grandparent" for a process, display only.
QString processChain(qint64 pid);
void closeAccepted(qintptr descriptor) noexcept;
#ifdef AUTOMATION_SECURITY_TEST_USER
// Test builds of the security code only: the user every ownership and peer
// check compares against, or -1 for the effective user.
void pretendUser(long user);
#endif
QString endpointName(const QString& directory, const QString& randomName);

}  // namespace SecurityDetail
}  // namespace Live
}  // namespace GroundzeroAutomation
