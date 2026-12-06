#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_random.h>
#include <esp_wifi.h>

#include "link.h"
#include "scenes.h"
#include "render_grid.h"
#include "radar.h"

constexpr uint8_t dataPin = 4, clockPin = 5, hallPin = 7;
constexpr uint32_t minHallUs = 18000, maxHallUs = 350000;
constexpr size_t ledFrameSize = 4 + 4 * scenes::leds + 8;
const IPAddress statorIp(192, 168, 4, 1), rotorIp(192, 168, 4, pov::rotorHost);

SPIClass strip(FSPI);
portMUX_TYPE hallMux = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE sceneMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t hallLast = 0, turnNumber = 0, hallPeriods[3]{};
volatile uint8_t periodCount = 0;
struct Hall {
  uint32_t last, turn, newest, previous, older;
  uint8_t count;
};
struct SceneRequest {
  uint32_t scene = 1, clock = 0, clockAtMs = 0;
  char radarText[pov::radarTextBytes + 1] = "POV-19";
};
SceneRequest request;
uint32_t activeScene = 0;
uint8_t dark[ledFrameSize]{}, pixels[ledFrameSize]{};
constexpr uint8_t fefmScene = 3;
constexpr uint16_t fefmColumns = scenes::columns[fefmScene];
alignas(4) uint8_t fefmFrames[fefmColumns][ledFrameSize];
uint32_t fefmPeriodUs = 0;
uint32_t columnBudget[pov::lastScene + 1]{};
scenes::Frame activeFrame;
RenderGrid grid;
bool inTurn = false, lit = false;
uint16_t missedThisTurn = 0;
struct RenderStats {
  uint32_t skipped = 0, syncLoss = 0;
  uint16_t columns = 0, frame = 0;
}; // Published at Hall boundaries while sceneMux is held.
RenderStats renderStats;
uint32_t requestSince = 0, activeSince = 0, lastDrawnTurn = 0;
uint32_t textSince = 0, sceneNow = 0;
uint8_t previousRequest = 255;
uint16_t activeColumns = 0;
int previousColumn = -1;

void IRAM_ATTR onHall() {
  const uint32_t now = micros();
  portENTER_CRITICAL_ISR(&hallMux);
  const uint32_t elapsed = now - hallLast;
  if (!hallLast || elapsed >= minHallUs) {
    if (hallLast && elapsed <= maxHallUs) {
      hallPeriods[2] = hallPeriods[1];
      hallPeriods[1] = hallPeriods[0];
      hallPeriods[0] = elapsed;
      if (periodCount < 3) ++periodCount;
    } else {
      periodCount = 0;
    }
    hallLast = now;
    ++turnNumber;
  }
  portEXIT_CRITICAL_ISR(&hallMux);
}

Hall hallSnapshot() {
  portENTER_CRITICAL(&hallMux);
  const Hall h{hallLast, turnNumber, hallPeriods[0], hallPeriods[1], hallPeriods[2], periodCount};
  portEXIT_CRITICAL(&hallMux);
  return h;
}

uint32_t median(const Hall& h) {
  return max(min(h.newest, h.previous), min(max(h.newest, h.previous), h.older));
}

uint32_t displayPeriod(const Hall& hall) {
  if (!hall.count) return 0;
  const uint32_t turn = hall.count >= 3 ? median(hall) : hall.newest;
  return micros() - hall.last <= min(maxHallUs, turn + turn / 2 + 5000) ? turn : 0;
}

void sendColumn(uint8_t* bytes, uint32_t rate) {
  strip.beginTransaction(SPISettings(rate, MSBFIRST, SPI_MODE0));
  strip.writeBytes(bytes, sizeof(dark));
  strip.endTransaction();
}

void updateScene(const SceneRequest& selected, uint32_t now, uint32_t period) {
  if (selected.scene != previousRequest) {
    previousRequest = selected.scene;
    requestSince = now;
  }
  const uint8_t id = selected.scene ? selected.scene :
      1 + ((now - requestSince) / 10000) % pov::lastScene;
  if (activeFrame.scene != id || !inTurn) {
    activeSince = now;
    grid.reset();
  }
  activeFrame = scenes::chooseFrame(id, now - activeSince);
  if (id == pov::textScene) {
    const bool changed = radar::setText(selected.radarText);
    if (activeSince == now || changed) textSince = now;
  }
  sceneNow = now;
  if (id == 2) {
    scenes::updateClock(selected.clock ? selected.clock + (now - selected.clockAtMs) / 1000 : 0);
  }

  if (id == fefmScene) {
    // Train timing only from complete turns; the Hall edge still anchors phase.
    const uint32_t delta = period > fefmPeriodUs ? period - fefmPeriodUs : fefmPeriodUs - period;
    if (!fefmPeriodUs || delta > fefmPeriodUs / 8) {
      fefmPeriodUs = period;
    } else {
      fefmPeriodUs = (3 * fefmPeriodUs + period + 2) / 4;
    }
    activeColumns = min(period, fefmPeriodUs) / fefmColumns >= columnBudget[id] + 25
        ? fefmColumns : 0;
  } else {
    fefmPeriodUs = 0;
    activeColumns = grid.choose(scenes::columns[id], period, columnBudget[id]);
  }
}

void networkTask(void*) {
  WiFiUDP udp;
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA) ||
      esp_wifi_set_max_tx_power(pov::txPowerQuarterDbm) != ESP_OK ||
      !WiFi.config(rotorIp, statorIp, IPAddress(255, 255, 255, 0))) {
    Serial.println("NETWORK_INIT failed");
    vTaskDelete(nullptr);
    return;
  }
  WiFi.setAutoReconnect(false);
  const uint32_t boot = esp_random();
  uint32_t sequence = 0, lastConnect = millis() - 10000, lastSend = 0, responded = 0;
  bool ready = false;
  uint32_t lastLogMs = 0;
  for (;;) {
    const uint32_t now = millis();
    if (WiFi.status() != WL_CONNECTED) {
      if (ready) {
        udp.stop();
        ready = false;
      }
      if (now - lastConnect >= 10000) {
        lastConnect = now;
        WiFi.begin(pov::ssid, pov::password, pov::channel);
      }
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }
    if (!ready) ready = udp.begin(pov::rotorPort);
    if (!ready) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    const int size = udp.parsePacket();
    if (size > 0) {
      const bool radarPacket = size == sizeof(pov::RadarCommand);
      if ((size == sizeof(pov::Command) || radarPacket) && udp.remoteIP() == statorIp &&
          udp.remotePort() == pov::statorPort) {
        pov::RadarCommand packet{};
        const auto& cmd = packet.command;
        if (udp.read(reinterpret_cast<uint8_t*>(&packet), size) == size &&
            cmd.version == pov::protocol && cmd.boot == boot &&
            cmd.packet == sequence && cmd.packet != responded && cmd.scene <= pov::lastScene) {
          responded = cmd.packet;
          portENTER_CRITICAL(&sceneMux);
          request.scene = cmd.scene;
          request.clock = cmd.localClockSeconds;
          request.clockAtMs = now;
          if (radarPacket) {
            memcpy(request.radarText, packet.text, pov::radarTextBytes);
            request.radarText[pov::radarTextBytes] = 0;
          }
          portEXIT_CRITICAL(&sceneMux);
        }
      } else {
        udp.clear();
      }
    }

    if (now - lastSend >= 100) {
      lastSend = now;
      const Hall hall = hallSnapshot();
      const uint32_t period = displayPeriod(hall);
      portENTER_CRITICAL(&sceneMux);
      const uint32_t showing = activeScene;
      const RenderStats stats = renderStats;
      portEXIT_CRITICAL(&sceneMux);
      const pov::Telemetry msg{
          pov::protocol, boot, ++sequence, hall.turn, period ? hall.newest : 0,
          period && hall.count >= 3 ? period : 0, showing};
      if (udp.beginPacket(statorIp, pov::statorPort)) {
        udp.write(reinterpret_cast<const uint8_t*>(&msg), sizeof(msg));
        udp.endPacket();
      }
      if (Serial && now - lastLogMs >= 2000) {
        lastLogMs = now;
        char line[144];
        const int n = snprintf(line, sizeof(line),
            "SCENE=%u FRAME=%u HZ=%.2f COLUMNS=%u SKIPPED_TOTAL=%lu SYNC_LOST_TOTAL=%lu\n",
            unsigned(showing), unsigned(stats.frame), period ? 1000000.0 / period : 0.0,
            unsigned(stats.columns), (unsigned long)stats.skipped, (unsigned long)stats.syncLoss);
        if (n > 0 && n < int(sizeof(line)) && Serial.availableForWrite() >= n) {
          Serial.write(reinterpret_cast<const uint8_t*>(line), n);
        }
      }
    }
    vTaskDelay(1);
  }
}

void setup() {
  Serial.begin(115200);
  strip.begin(clockPin, -1, dataPin, -1);
  for (int i = 0; i < scenes::leds; ++i) dark[4 + i * 4] = 0xe0 | 8;
  memset(dark + 4 + 4 * scenes::leds, 0xff, 8);
  memcpy(pixels, dark, sizeof(dark));
  sendColumn(dark, scenes::rates[1]);
  scenes::buildClockGrid();
  radar::build();
  const auto logo = scenes::chooseFrame(fefmScene, 0);
  for (uint16_t column = 0; column < fefmColumns; ++column) {
    memcpy(fefmFrames[column], dark, sizeof(dark));
    scenes::prepareColumn(fefmFrames[column], logo, column, fefmColumns);
  }

  for (uint8_t id = 1; id <= pov::lastScene; ++id) {
    const auto frame = scenes::chooseFrame(id, 0);
    for (int i = 0; i < 6; ++i) {
      const auto columns = scenes::columns[id];
      uint32_t shortest = UINT32_MAX;
      for (int trial = 0; trial < 3; ++trial) {
        const uint32_t start = micros();
        if (id == pov::radarScene) {
          radar::draw(pixels, (i * columns) / 6, columns, 0);
        } else if (id == pov::textScene) {
          radar::drawText(pixels, (i * columns) / 6, columns, 0);
        } else if (id != fefmScene) {
          scenes::prepareColumn(pixels, frame, (i * columns) / 6, columns);
        }
        sendColumn(dark, scenes::rates[id]);
        shortest = min(shortest, micros() - start);
      }
      columnBudget[id] = max(columnBudget[id], shortest);
    }
  }
  pinMode(hallPin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(hallPin), onHall, FALLING);
  if (xTaskCreate(networkTask, "pov-link", 5120, nullptr, 1, nullptr) != pdPASS) {
    Serial.println("Cannot start network task");
  }
}

void blankDisplay() {
  if (!lit) return;
  sendColumn(dark, scenes::rates[1]);
  lit = false;
}

void loop() {
  const auto hall = hallSnapshot();
  const uint32_t period = displayPeriod(hall);
  if (!period) {
    if (inTurn) {
      blankDisplay();
      inTurn = false;
      fefmPeriodUs = 0;
      portENTER_CRITICAL(&sceneMux);
      ++renderStats.syncLoss;
      renderStats.columns = 0;
      activeScene = 0;
      portEXIT_CRITICAL(&sceneMux);
    }
    delay(1);
    return;
  }

  if (!inTurn || lastDrawnTurn != hall.turn) {
    const uint16_t previousMisses = inTurn && activeColumns
        ? missedThisTurn + (activeColumns - (previousColumn + 1)) : 0;
    if (inTurn && activeFrame.scene != fefmScene) grid.observe(activeColumns, previousMisses);
    portENTER_CRITICAL(&sceneMux);
    const SceneRequest selected = request;
    portEXIT_CRITICAL(&sceneMux);
    updateScene(selected, millis(), period);
    inTurn = true;
    lastDrawnTurn = hall.turn;
    previousColumn = -1;
    missedThisTurn = 0;
    portENTER_CRITICAL(&sceneMux);
    renderStats.skipped += previousMisses;
    renderStats.columns = activeColumns;
    renderStats.frame = activeFrame.index;
    activeScene = activeColumns ? activeFrame.scene : 0;
    portEXIT_CRITICAL(&sceneMux);
  }

  const uint32_t elapsed = micros() - hall.last;
  const uint32_t drawPeriod = fefmPeriodUs ? fefmPeriodUs : period;
  if (!activeColumns) {
    blankDisplay();
    delay(1);
    return;
  }
  if (elapsed >= drawPeriod) {
    // Only keep the final column for one extra slot while waiting for Hall.
    if (elapsed >= drawPeriod + drawPeriod / activeColumns) blankDisplay();
    return;
  }
  const int column = elapsed * activeColumns / drawPeriod;
  if (column == previousColumn) return;
  missedThisTurn += column - previousColumn - 1;
  const int phase = (column + activeColumns / 8) % activeColumns;
  if (activeFrame.scene == fefmScene) {
    sendColumn(fefmFrames[phase], scenes::rates[fefmScene]);
  } else if (activeFrame.scene == pov::radarScene) {
    radar::draw(pixels, phase, activeColumns, sceneNow - activeSince);
    sendColumn(pixels, scenes::rates[pov::radarScene]);
  } else if (activeFrame.scene == pov::textScene) {
    radar::drawText(pixels, phase, activeColumns, sceneNow - textSince);
    sendColumn(pixels, scenes::rates[pov::textScene]);
  } else {
    scenes::prepareColumn(pixels, activeFrame, phase, activeColumns);
    sendColumn(pixels, scenes::rates[activeFrame.scene]);
  }
  previousColumn = column;
  lit = true;
}
