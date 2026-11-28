#include "mcp_live_calibration.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QString>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <vector>

#ifdef Q_OS_MACOS
#include <pthread/qos.h>
#endif

namespace {

constexpr int Repetitions = 5;
constexpr uint32_t TableWords = 1u << 18;
constexpr uint32_t Steps = 3000000;

struct Sample {
  double ms;
  uint64_t checksum;
};

Sample runWorkload() {
  const auto begin = std::chrono::steady_clock::now();
  std::vector<uint32_t> table(TableWords);
  uint64_t state = 0x9E3779B97F4A7C15ull;
  for (uint32_t& word : table) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    word = uint32_t(state >> 16);
  }
  uint32_t index = 0;
  uint64_t checksum = 0;
  for (uint32_t step = 0; step < Steps; ++step) {
    index = table[index & (TableWords - 1)] ^ (step * 2654435761u);
    checksum += index;
  }
  const std::chrono::duration<double, std::milli> elapsed =
      std::chrono::steady_clock::now() - begin;
  return {elapsed.count(), checksum};
}

#ifdef Q_OS_MACOS
QString threadQos() {
  switch (qos_class_self()) {
  case QOS_CLASS_USER_INTERACTIVE:
    return "user-interactive";
  case QOS_CLASS_USER_INITIATED:
    return "user-initiated";
  case QOS_CLASS_DEFAULT:
    return "default";
  case QOS_CLASS_UTILITY:
    return "utility";
  case QOS_CLASS_BACKGROUND:
    return "background";
  case QOS_CLASS_UNSPECIFIED:
    return "unspecified";
  }
  return "unknown";
}
#endif

}  // namespace

QJsonObject measureMcpLiveCalibration() {
  std::vector<double> times;
  QJsonArray samples;
  uint64_t checksum = 0;
  for (int repetition = 0; repetition < Repetitions; ++repetition) {
    const Sample sample = runWorkload();
    times.push_back(sample.ms);
    samples.append(sample.ms);
    checksum = sample.checksum;
  }
  std::sort(times.begin(), times.end());
  QJsonObject result{{"samples_ms", samples},
                     {"median_ms", times[times.size() / 2]},
                     {"checksum", QString::number(checksum, 16)}};
#ifdef Q_OS_MACOS
  result.insert("qos", threadQos());
#endif
  return result;
}

int printMcpLiveCalibration() {
  std::cout << QJsonDocument(measureMcpLiveCalibration()).toJson(QJsonDocument::Compact).constData()
            << std::endl;
  return 0;
}
