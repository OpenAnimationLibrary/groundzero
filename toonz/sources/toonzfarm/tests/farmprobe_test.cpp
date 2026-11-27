// SPDX-License-Identifier: BSD-3-Clause

// On Windows the farm controller tests whether a server answers by running the
// connection attempt on a thread and waiting a short time for it. The wait set
// its event whatever the attempt returned, so a server that refused the
// connection was reported as connected, and a late attempt signalled an event
// the caller had already closed. TFarmProbe::answersWithin gives the caller the
// attempt's own answer within the time.
//
// This test checks that an attempt that succeeds is true, one that fails or
// throws is false, and one that is still running when the time is up is false
// and does not touch the caller's state when it ends afterwards.

#include "tfarmprobe.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

using std::chrono::milliseconds;

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

void answerIsTheAttemptsAnswer() {
  require(TFarmProbe::answersWithin(milliseconds(2000), [] { return true; }),
          "an attempt that connected was reported as not connected");
  require(!TFarmProbe::answersWithin(milliseconds(2000), [] { return false; }),
          "an attempt that was refused was reported as connected");
  std::cout << "  the answer is the attempt's own" << std::endl;
}

void anExceptionIsNoAnswer() {
  require(!TFarmProbe::answersWithin(
              milliseconds(2000),
              []() -> bool { throw std::runtime_error("unreachable"); }),
          "an attempt that threw was reported as connected");
  std::cout << "  an attempt that throws is not connected" << std::endl;
}

void aSlowAttemptTimesOutAndEndsAlone() {
  auto release       = std::make_shared<std::atomic<bool>>(false);
  auto ended         = std::make_shared<std::atomic<bool>>(false);
  const auto started = std::chrono::steady_clock::now();
  const bool answered =
      TFarmProbe::answersWithin(milliseconds(100), [release, ended] {
        while (!release->load()) std::this_thread::sleep_for(milliseconds(5));
        ended->store(true);
        return true;
      });
  const auto waited = std::chrono::steady_clock::now() - started;
  require(!answered,
          "an attempt still running at the deadline was reported as connected");
  require(waited < std::chrono::seconds(5),
          "the wait did not end at the deadline");
  require(!ended->load(), "the attempt ended before it was released");
  release->store(true);
  for (int i = 0; i < 400 && !ended->load(); ++i)
    std::this_thread::sleep_for(milliseconds(5));
  require(ended->load(), "a late attempt did not end on its own");
  std::cout << "  an attempt past the deadline is not connected and ends alone"
            << std::endl;
}

}  // namespace

int main() {
  try {
    answerIsTheAttemptsAnswer();
    anExceptionIsNoAnswer();
    aSlowAttemptTimesOutAndEndsAlone();
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "farmprobe: PASS" << std::endl;
  return 0;
}
