#pragma once

#include <QElapsedTimer>
#include <iostream>

// UI thread only. The opt-in trace adds no event filters or polling.
namespace StartupTiming {
inline QElapsedTimer clock;
inline bool waitingForViewer = false;
inline bool waitingForBrush  = false;

inline void begin() {
  if (qEnvironmentVariableIntValue("GROUNDZERO_STARTUP_TIMING") != 1) return;
  clock.start();
  waitingForViewer = waitingForBrush = true;
}

inline void mark(const char* stage) {
  if (clock.isValid())
    std::cerr << "groundzero-startup " << clock.elapsed() << " ms " << stage
              << std::endl;
}
}  // namespace StartupTiming
