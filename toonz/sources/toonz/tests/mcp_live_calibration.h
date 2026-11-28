#pragma once

#include <QJsonObject>

/// Time a fixed CPU workload on the calling thread, to say how fast the machine runs this
/// process right now. The workload is the same on every call and every machine: a table fill,
/// then dependent loads through it. Run it unloaded for the reference, and during a live run to
/// see how much slower that run's machine was.
/// Returns:
///   samples_ms (one per repetition), median_ms, checksum (equal on every call; it proves the
///   same work was timed) and, on macOS, qos (the calling thread's quality-of-service class).
QJsonObject measureMcpLiveCalibration();

/// Print one calibration as a JSON line on standard output, for `--test-live-calibration`.
/// Returns:
///   Zero.
int printMcpLiveCalibration();
