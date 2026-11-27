#pragma once

#include <cstddef>
#include <string>

namespace GroundzeroAutomation {

// The most bytes a process passes to its standard error, and the longest
// message it passes whole. They are the bounds the MCP adapter puts on a
// worker's standard error (tools/mcp/src/stderr-relay.ts), so a worker started
// without the adapter, by a harness or a person, is held to the same ones.
constexpr std::size_t StderrTotalBytes = 1024 * 1024;
constexpr std::size_t StderrLineChars  = 4096;

// Decides what of a process's standard error passes. The caller serialises
// calls.
class StderrBound final {
public:
  explicit StderrBound(std::size_t totalBytes = StderrTotalBytes,
                       std::size_t lineChars  = StderrLineChars);

  // What to write for one message: the message cut at the line limit (a
  // multi-byte character is never split) and ended with a newline. The message
  // that would take the total past its limit gets one notice instead, and
  // later messages get nothing.
  std::string admit(const std::string& message);

  // The bytes of the messages that were not passed.
  std::size_t dropped() const { return m_dropped; }

private:
  std::size_t m_totalBytes;
  std::size_t m_lineChars;
  std::size_t m_sent    = 0;
  std::size_t m_dropped = 0;
  bool m_exhausted      = false;
};

// Passes the process's Qt messages (qDebug, qWarning, qCritical and what the
// libraries log through them) to standard error through a StderrBound. A fatal
// message always passes. Text a library writes straight to standard error is
// not bounded.
void boundStandardError();

}  // namespace GroundzeroAutomation
