#pragma once

#ifndef TFARMPROBE_H
#define TFARMPROBE_H

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

//------------------------------------------------------------------------------

namespace TFarmProbe {

//! Runs \b probe on a thread of its own and waits at most \b timeout for it.
/*!
  The answer is true only when the probe returned true within the time. A
  probe that returned false, threw, or is still running when the time is up
  gives false. The probe keeps its thread until it ends, so it must hold
  nothing of the caller's: its captures are copies.
*/
inline bool answersWithin(std::chrono::milliseconds timeout,
                          std::function<bool()> probe) {
  struct State {
    std::mutex mutex;
    std::condition_variable answered;
    bool finished = false;
    bool answer   = false;
  };
  auto state = std::make_shared<State>();
  std::thread([state, probe = std::move(probe)]() {
    bool answer = false;
    try {
      answer = probe();
    } catch (...) {
      // an exception cannot leave this thread, and a probe that threw did not
      // get an answer
      answer = false;
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    state->answer   = answer;
    state->finished = true;
    state->answered.notify_one();
  }).detach();
  std::unique_lock<std::mutex> lock(state->mutex);
  return state->answered.wait_for(lock, timeout, [&state] {
    return state->finished;
  }) && state->answer;
}

}  // namespace TFarmProbe

#endif
