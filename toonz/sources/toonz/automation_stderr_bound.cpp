#include "automation_stderr_bound.h"

#include <QByteArray>
#include <QString>
#include <QtGlobal>

#include <cstdio>
#include <mutex>

namespace GroundzeroAutomation {
namespace {

constexpr const char* Truncated = " [truncated]";

// The message cut to `limit` bytes, backed up to the start of a UTF-8
// character.
std::string cutMessage(const std::string& message, std::size_t limit) {
  if (message.size() <= limit) return message;
  std::size_t end = limit;
  while (end > 0 && (static_cast<unsigned char>(message[end]) & 0xC0) == 0x80)
    --end;
  return message.substr(0, end) + Truncated;
}

std::mutex boundLock;
StderrBound standardError;

void boundedMessage(QtMsgType type, const QMessageLogContext& context,
                    const QString& message) {
  const QByteArray formatted =
      qFormatLogMessage(type, context, message).toLocal8Bit();
  std::string text;
  if (type == QtFatalMsg) {
    text = std::string(formatted.constData(), std::size_t(formatted.size())) +
           '\n';
  } else {
    const std::lock_guard<std::mutex> guard(boundLock);
    text = standardError.admit(
        std::string(formatted.constData(), std::size_t(formatted.size())));
  }
  if (text.empty()) return;
  (void)std::fwrite(text.data(), 1, text.size(), stderr);
  std::fflush(stderr);
}

}  // namespace

StderrBound::StderrBound(std::size_t totalBytes, std::size_t lineChars)
    : m_totalBytes(totalBytes), m_lineChars(lineChars) {}

std::string StderrBound::admit(const std::string& message) {
  if (m_exhausted) {
    m_dropped += message.size() + 1;
    return {};
  }
  const std::string text = cutMessage(message, m_lineChars) + '\n';
  if (m_sent + text.size() <= m_totalBytes) {
    m_sent += text.size();
    return text;
  }
  m_exhausted = true;
  m_dropped += message.size() + 1;
  return "automation-worker: standard error passed " +
         std::to_string(m_totalBytes) + " bytes; the rest is dropped\n";
}

void boundStandardError() { qInstallMessageHandler(boundedMessage); }

}  // namespace GroundzeroAutomation
