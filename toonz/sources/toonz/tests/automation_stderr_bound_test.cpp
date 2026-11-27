#include "tests/automation_stderr_bound_test.h"
#include "automation_stderr_bound.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

void ordinaryMessagesPassWhole() {
  StderrBound bound;
  require(bound.admit("a short message") == "a short message\n",
          "A message under every limit was changed.");
  require(bound.admit("") == "\n", "An empty message did not pass as a line.");
  require(bound.dropped() == 0, "Nothing was dropped yet something was counted.");
}

void aLongMessageIsCutAndMarked() {
  StderrBound bound(1024 * 1024, 16);
  const std::string out = bound.admit(std::string(40, 'x'));
  require(out == std::string(16, 'x') + " [truncated]\n",
          "A message over the line limit was not cut at it and marked: " + out);
  require(bound.admit(std::string(16, 'y')) == std::string(16, 'y') + "\n",
          "A message exactly at the line limit was cut.");
}

void aCutNeverSplitsACharacter() {
  // Each "é" takes two bytes; a cut after 5 bytes would stand inside the third.
  StderrBound bound(1024 * 1024, 5);
  const std::string out = bound.admit("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
  require(out == "\xC3\xA9\xC3\xA9 [truncated]\n",
          "A multi-byte character was split by the cut: " + out);
}

void theTotalIsCappedWithOneNotice() {
  const std::size_t total = 10 * 1024;
  StderrBound bound(total, 4096);
  const std::string message(1023, 'z');  // 1024 bytes with its newline
  std::size_t written = 0;
  int notices         = 0;
  for (int index = 0; index < 100; ++index) {
    const std::string out = bound.admit(message);
    written += out.size();
    if (out.find("the rest is dropped") != std::string::npos) ++notices;
  }
  require(notices == 1, "The cap did not give exactly one notice: " + std::to_string(notices));
  require(written <= total + 128,
          "More than the cap and its notice passed: " + std::to_string(written));
  require(written > total - 1024, "The cap passed far less than it allows.");
  require(bound.dropped() >= 89 * 1024,
          "The dropped bytes were not counted: " + std::to_string(bound.dropped()));
  require(bound.admit("later").empty(), "A message after the notice passed.");
}

void aMessageThatExactlyFillsTheCapPassesAndTheNextGetsTheNotice() {
  StderrBound exact(10, 4096);
  require(exact.admit("123456789") == "123456789\n",
          "A message that exactly fills the cap was refused.");
  require(exact.admit("x").find("the rest is dropped") != std::string::npos,
          "The message after a full cap did not get the notice.");
}

}  // namespace

void runAutomationStderrBoundTests() {
  ordinaryMessagesPassWhole();
  aLongMessageIsCutAndMarked();
  aCutNeverSplitsACharacter();
  theTotalIsCappedWithOneNotice();
  aMessageThatExactlyFillsTheCapPassesAndTheNextGetsTheNotice();
  std::cout << "automation-stderr-bound-test: the bound caps and cuts PASS"
            << std::endl;
}

}  // namespace GroundzeroAutomation
