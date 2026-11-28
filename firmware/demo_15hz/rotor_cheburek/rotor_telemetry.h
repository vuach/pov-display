#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <cmath>
#include "hall_period_stats.h"

namespace rotorTelemetry {

constexpr uint32_t stopUs = 1500000;
constexpr uint32_t reportMs = 1000;
constexpr double rpmToOmega = 6.283185307179586 / 60.0;
constexpr uint32_t summaryVersion = 3;
constexpr uint32_t hallStatsVersion = 5;
constexpr uint32_t minRunTurns = 10;
constexpr char summaryKey[] = "last-v3";

struct Snapshot {
  uint32_t version;
  uint32_t turns;
  uint32_t runId;
  float rpm;
  float meanRpm;
  float sigmaRpm;
  bool running;
  uint32_t rejected;
  HallPeriodStats periods;
};

portMUX_TYPE snapshotMux = portMUX_INITIALIZER_UNLOCKED;
Snapshot latest{};
uint32_t runId = 0;
uint32_t turns = 0, lastTurnUs = 0, rejectedEdges = 0;
uint64_t totalUs = 0;
double meanRpm = 0, weightedM2 = 0;
HallPeriodStats periods;
uint32_t recentPeriods[7]{};
uint32_t liveRpm = 0;

void publish(bool running, float rpm) {
  // A short series after stopping must not replace the last complete run.
  if (turns < minRunTurns) return;
  const float sigma = totalUs ? sqrt(fmax(0.0, weightedM2 / totalUs)) : 0;
  const Snapshot sample{summaryVersion, turns, runId, rpm,
                        static_cast<float>(meanRpm), sigma, running, rejectedEdges, periods};
  uint32_t medianRpm = 0;
  if (running) {
    uint32_t sorted[7];
    for (size_t i = 0; i < 7; ++i) {
      size_t j = i;
      while (j && sorted[j - 1] > recentPeriods[i]) {
        sorted[j] = sorted[j - 1];
        --j;
      }
      sorted[j] = recentPeriods[i];
    }
    medianRpm = 60000000UL / sorted[3];
  }
  portENTER_CRITICAL(&snapshotMux);
  latest = sample;
  liveRpm = medianRpm;
  portEXIT_CRITICAL(&snapshotMux);
}

void onTurn(uint32_t hallUs, uint32_t periodUs) {
  if (!periodUs || periodUs >= stopUs) return;
  ++turns;
  recentPeriods[(turns - 1) % 7] = periodUs;
  periods.add(periodUs);
  totalUs += periodUs;
  const double rpm = 60000000.0 / periodUs;
  const double delta = rpm - meanRpm;
  meanRpm += delta * periodUs / totalUs;
  weightedM2 += periodUs * delta * (rpm - meanRpm);
  lastTurnUs = hallUs;
  publish(true, rpm);
}

void checkStopped(uint32_t nowUs) {
  if (turns == 0 || nowUs - lastTurnUs < stopUs) return;
  publish(false, 0);
  ++runId;
  turns = 0;
  rejectedEdges = 0;
  totalUs = 0;
  meanRpm = 0;
  weightedM2 = 0;
  periods = {};
}

void countRejected(uint32_t count) {
  if (turns) rejectedEdges += count;
}

void printPeriods(const HallPeriodStats& stats) {
  Serial.printf("HALL_PERIOD_US MIN=%lu MAX=%lu SHORTEST=",
                static_cast<unsigned long>(stats.shortestUs[0]),
                static_cast<unsigned long>(stats.longestUs));
  for (size_t i = 0; i < stats.shortestCount && stats.shortestUs[i]; ++i) {
    Serial.printf("%s%lu", i ? "," : "", static_cast<unsigned long>(stats.shortestUs[i]));
  }
  Serial.println();
  Serial.print("HALL_BINS_US (noncumulative, upper exclusive)");
  for (size_t i = 0; i < stats.boundaryCount; ++i) {
    Serial.printf(" <%lu=%lu", static_cast<unsigned long>(stats.upperUs[i]),
                  static_cast<unsigned long>(stats.bins[i]));
  }
  Serial.printf(" >=%lu=%lu\n", static_cast<unsigned long>(stats.upperUs[stats.boundaryCount - 1]),
                static_cast<unsigned long>(stats.bins[stats.boundaryCount]));
}

void reportTask(void*) {
  Preferences prefs;
  const bool canSave = prefs.begin("pov-rpm", false);
  uint32_t lastSavedRun = UINT32_MAX;
  for (;;) {
    Snapshot sample;
    uint32_t controlRpm;
    portENTER_CRITICAL(&snapshotMux);
    sample = latest;
    controlRpm = liveRpm;
    portEXIT_CRITICAL(&snapshotMux);
    if (sample.version == summaryVersion && sample.turns > 0) {
      if (!sample.running && canSave && sample.runId != lastSavedRun) {
        if (prefs.putBytes(summaryKey, &sample, sizeof(sample)) == sizeof(sample)) {
          lastSavedRun = sample.runId;
        }
      }
      if (Serial) {
        Serial.printf("%s N=%lu RPM=%.1f AVG_RPM=%.2f SD_RPM=%.2f AVG_RAD_S=%.3f SD_RAD_S=%.3f MEDIAN_RPM=%u\n",
                      sample.running ? "RUN" : "LAST", static_cast<unsigned long>(sample.turns),
                      sample.rpm, sample.meanRpm, sample.sigmaRpm, sample.meanRpm * rpmToOmega,
                      sample.sigmaRpm * rpmToOmega, static_cast<unsigned>(controlRpm));
        if (!sample.running) {
          printPeriods(sample.periods);
          Serial.printf("HALL_FILTER MIN_ACCEPT_US=%lu REJECTED=%lu\n",
                        static_cast<unsigned long>(hallMinPeriodUs),
                        static_cast<unsigned long>(sample.rejected));
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(reportMs));
  }
}

void begin() {
  Preferences prefs;
  Snapshot saved{};
  if (prefs.begin("pov-rpm", true)) {
    if (prefs.getBytesLength(summaryKey) == sizeof(saved) &&
        prefs.getBytes(summaryKey, &saved, sizeof(saved)) == sizeof(saved) &&
        saved.version == summaryVersion && !saved.running && saved.turns >= minRunTurns) {
      latest = saved;
      runId = saved.runId + 1;
    }
    prefs.end();
  }
  xTaskCreate(reportTask, "pov-report", 4096, nullptr, 1, nullptr);
}

}  // namespace rotorTelemetry
