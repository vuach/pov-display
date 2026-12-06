#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <WebServer.h>
#include <esp_system.h>
#include <esp_wifi.h>

#include "control_page.h"
#include "link.h"
#include "motor.h"

constexpr uint8_t escPin = 6, stopPin = 21;
const IPAddress statorIp(192, 168, 4, 1), rotorIp(192, 168, 4, pov::rotorHost);
WiFiUDP udp;
WebServer web(80);
portMUX_TYPE uiMux = portMUX_INITIALIZER_UNLOCKED;
motor::Controller drive;
bool pwmReady = false, radioReady = false, haveTelemetry = false;
const char* networkStage = "NOT_STARTED";
esp_reset_reason_t resetReason = ESP_RST_UNKNOWN;
pov::Telemetry latest{};
uint32_t lastTelemetryMs = 0, lastReportMs = 0;
uint16_t writtenPulse = 0;

struct Controls {
  uint32_t scene = 1, localSeconds = 0, clockSetMs = 0;
  bool stop = false;
  char radarText[pov::radarTextBytes + 1] = "POV-19";
};
struct Status {
  const char* state = "WAIT";
  const char* reason = "";
  uint32_t milliHz = 0, requested = 1;
  int active = -1;
  uint16_t pulse = motor::idleUs;
  bool online = false, hall = false;
  uint32_t uptimeMs = 0, periodUs = 0, medianUs = 0, turn = 0, peakMilliHz = 0;
  int32_t packetAgeMs = -1;
  uint16_t peakPulse = motor::idleUs, beforePulse = motor::idleUs;
};
Controls controls;
Status status;
constexpr size_t traceCapacity = 48;
constexpr uint32_t traceIntervalMs = 500;
Status trace[traceCapacity];
size_t traceNext = 0, traceCount = 0;
bool traceFrozen = false;

const char* stateName() {
  switch (drive.state) {
    case motor::State::waiting: return "WAIT";
    case motor::State::spinup: return "START";
    case motor::State::running: return drive.pulse == motor::maxUs ? "LIMIT" : "RUN";
    case motor::State::stopped: return "STOP";
  }
  return "STOP";
}

void selectScene(uint32_t id) {
  portENTER_CRITICAL(&uiMux);
  controls.scene = id;
  portEXIT_CRITICAL(&uiMux);
}

Controls controlSnapshot() {
  portENTER_CRITICAL(&uiMux);
  const Controls snapshot = controls;
  portEXIT_CRITICAL(&uiMux);
  return snapshot;
}

void publishStatus(Status next) {
  portENTER_CRITICAL(&uiMux);
  next.peakMilliHz = max(status.peakMilliHz, next.milliHz);
  next.peakPulse = max(status.peakPulse, next.pulse);
  const bool changed = strcmp(next.state, status.state) != 0 ||
                       next.online != status.online || next.hall != status.hall;
  status = next;
  if (!traceFrozen && (traceCount == 0 || changed ||
      next.uptimeMs - trace[(traceNext + traceCapacity - 1) % traceCapacity].uptimeMs >= traceIntervalMs)) {
    trace[traceNext] = next;
    traceNext = (traceNext + 1) % traceCapacity;
    if (traceCount < traceCapacity) ++traceCount;
    traceFrozen = strcmp(next.state, "STOP") == 0;
  }
  portEXIT_CRITICAL(&uiMux);
}

void serveStatus() {
  portENTER_CRITICAL(&uiMux);
  const Status s = status;
  portEXIT_CRITICAL(&uiMux);
  char json[640];
  snprintf(json, sizeof(json),
           "{\"state\":\"%s\",\"reason\":\"%s\",\"hz\":%.3f,\"pwm\":%u,"
           "\"online\":%s,\"hall\":%s,\"requested\":%lu,\"active\":%d,"
           "\"wifi\":\"%s\",\"reset\":%d,\"brownout\":%s,\"uptime_ms\":%lu,"
           "\"packet_age_ms\":%ld,\"period_us\":%lu,\"median_us\":%lu,"
           "\"peak_hz\":%.3f,\"peak_pwm\":%u}",
           s.state, s.reason, s.milliHz / 1000.0, unsigned(s.pulse),
           s.online ? "true" : "false", s.hall ? "true" : "false",
           (unsigned long)s.requested, s.active, networkStage, int(resetReason),
           resetReason == ESP_RST_BROWNOUT ? "true" : "false",
           (unsigned long)s.uptimeMs, long(s.packetAgeMs),
           (unsigned long)s.periodUs, (unsigned long)s.medianUs,
           s.peakMilliHz / 1000.0, unsigned(s.peakPulse));
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", json);
}

void serveLog() {
  // Only the HTTP task uses this copy, so formatting can run outside the lock.
  static Status copy[traceCapacity];
  portENTER_CRITICAL(&uiMux);
  const size_t count = traceCount;
  const size_t first = (traceNext + traceCapacity - count) % traceCapacity;
  for (size_t i = 0; i < count; ++i) copy[i] = trace[(first + i) % traceCapacity];
  const bool frozen = traceFrozen;
  const Status current = status;
  portEXIT_CRITICAL(&uiMux);

  String log;
  if (!log.reserve(10800)) {
    web.send(503, "text/plain", "Not enough memory for log");
    return;
  }
  char line[256];
  snprintf(line, sizeof(line),
           "POV-19 WIFI=%s RESET=%d%s PEAK_HZ=%.3f PEAK_PWM=%u HISTORY=%s\n",
           networkStage, int(resetReason), resetReason == ESP_RST_BROWNOUT ? " BROWNOUT" : "",
           current.peakMilliHz / 1000.0, unsigned(current.peakPulse),
           frozen ? "FROZEN_AT_STOP" : "LIVE");
  log += line;
  for (size_t i = 0; i <= count; ++i) {
    const Status& s = i == count ? current : copy[i];
    snprintf(line, sizeof(line),
             "%sT_MS=%lu STATE=%s HZ=%.3f PWM=%u PREV_PWM=%u LINK=%u AGE_MS=%ld "
             "HALL=%u PERIOD_US=%lu MEDIAN_US=%lu TURN=%lu SCENE=%d %s\n",
             i == count ? "NOW " : "", (unsigned long)s.uptimeMs, s.state,
             s.milliHz / 1000.0, unsigned(s.pulse), unsigned(s.beforePulse),
             unsigned(s.online), long(s.packetAgeMs), unsigned(s.hall),
             (unsigned long)s.periodUs, (unsigned long)s.medianUs,
             (unsigned long)s.turn, s.active, s.reason);
    log += line;
  }
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "text/plain; charset=utf-8", log);
}

void webTask(void*) {
  web.on("/", HTTP_GET, [] {
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "text/html; charset=utf-8", controlPage);
  });
  web.on("/log", HTTP_GET, serveLog);
  web.on("/status", HTTP_GET, serveStatus);
  web.on("/scene", HTTP_POST, [] {
    const String id = web.arg("id");
    if (id == "10") {
      selectScene(pov::textScene);
    } else if (id.length() == 1 && id[0] >= '0' && id[0] <= '9') {
      selectScene(id[0] - '0');
    } else {
      web.send(400, "text/plain", "Scene must be 0-10");
      return;
    }
    web.send(202, "text/plain", "Scene queued");
  });
  web.on("/radar-text", HTTP_GET, [] {
    const auto current = controlSnapshot();
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "text/plain; charset=utf-8", current.radarText);
  });
  web.on("/radar-text", HTTP_POST, [] {
    if (!web.hasArg("text")) {
      web.send(400, "text/plain", "Text is missing");
      return;
    }
    const String value = web.arg("text");
    if (value.length() > pov::radarTextBytes) {
      web.send(400, "text/plain", "Text is longer than 64 UTF-8 bytes");
      return;
    }
    for (size_t i = 0; i < value.length(); ++i) {
      if (uint8_t(value[i]) < 32 || uint8_t(value[i]) == 127) {
        web.send(400, "text/plain", "Only one line is allowed");
        return;
      }
    }
    portENTER_CRITICAL(&uiMux);
    memset(controls.radarText, 0, sizeof(controls.radarText));
    memcpy(controls.radarText, value.c_str(), value.length());
    portEXIT_CRITICAL(&uiMux);
    web.send(204, "text/plain", "");
  });
  web.on("/clock", HTTP_POST, [] {
    const String value = web.arg("seconds");
    if (value.length() != 10 || strspn(value.c_str(), "0123456789") != 10) {
      web.send(400, "text/plain", "Invalid time");
      return;
    }
    const unsigned long seconds = strtoul(value.c_str(), nullptr, 10);
    if (seconds < 1700000000UL || seconds > 4100000000UL) {
      web.send(400, "text/plain", "Invalid time");
      return;
    }
    const uint32_t now = millis();
    portENTER_CRITICAL(&uiMux);
    controls.localSeconds = seconds;
    controls.clockSetMs = now;
    portEXIT_CRITICAL(&uiMux);
    web.send(204, "text/plain", "");
  });
  web.on("/stop", HTTP_POST, [] {
    portENTER_CRITICAL(&uiMux);
    controls.stop = true;
    portEXIT_CRITICAL(&uiMux);
    web.send(202, "text/plain", "Stop queued");
  });
  web.begin();
  for (;;) {
    web.handleClient();
    vTaskDelay(1);
  }
}

bool startAccessPoint() {
  networkStage = "AP_MODE";
  if (!WiFi.mode(WIFI_AP)) return false;

  networkStage = "TX_POWER";
  const esp_err_t power = esp_wifi_set_max_tx_power(pov::txPowerQuarterDbm);
  if (power != ESP_OK) {
    Serial.printf("WIFI TX_POWER: %s\n", esp_err_to_name(power));
    return false;
  }

  networkStage = "SOFT_AP";
  if (!WiFi.softAP(pov::ssid, pov::password, pov::channel)) return false;

  networkStage = "AP_ADDRESS";
  const IPAddress actual = WiFi.softAPIP();
  if (actual != statorIp) {
    Serial.printf("WIFI AP_ADDRESS: expected %s, got %s\n",
                  statorIp.toString().c_str(), actual.toString().c_str());
    return false;
  }
  Serial.printf("WIFI AP_READY SSID=%s IP=%s CHANNEL=%u\n",
                pov::ssid, actual.toString().c_str(), unsigned(pov::channel));
  return true;
}

bool startNetwork() {
  WiFi.persistent(false);
  for (unsigned attempt = 1; attempt <= 3; ++attempt) {
    if (startAccessPoint()) {
      networkStage = "UDP";
      if (!udp.begin(pov::statorPort)) return false;
      networkStage = "WEB_TASK";
      if (xTaskCreate(webTask, "pov-web", 6144, nullptr, 1, nullptr) != pdPASS) return false;
      networkStage = "READY";
      return true;
    }
    Serial.printf("WIFI attempt=%u stage=%s FAILED\n", attempt, networkStage);
    WiFi.mode(WIFI_OFF);
    if (attempt < 3) delay(750);
  }
  return false;
}

void receiveTelemetry(uint32_t now, const Controls& current) {
  const int size = udp.parsePacket();
  if (size <= 0) return;
  if (size != sizeof(pov::Telemetry) || udp.remoteIP() != rotorIp ||
      udp.remotePort() != pov::rotorPort) {
    udp.clear();
    return;
  }
  pov::Telemetry packet{};
  if (udp.read(reinterpret_cast<uint8_t*>(&packet), sizeof(packet)) != sizeof(packet) ||
      packet.version != pov::protocol || packet.activeScene > pov::lastScene ||
      (packet.periodUs != 0 && (packet.periodUs < 18000 || packet.periodUs > 350000)) ||
      (packet.medianUs != 0 && (packet.medianUs < 18000 || packet.medianUs > 350000))) return;
  if (haveTelemetry && packet.boot == latest.boot &&
      int32_t(packet.packet - latest.packet) <= 0) return;
  latest = packet;
  haveTelemetry = true;
  lastTelemetryMs = now;

  const uint32_t clock = current.localSeconds ?
      current.localSeconds + (now - current.clockSetMs) / 1000 : 0;
  const pov::Command reply{pov::protocol, packet.boot, packet.packet, current.scene, clock};
  if (udp.beginPacket(rotorIp, pov::rotorPort)) {
    if (current.scene == pov::textScene || current.scene == 0) {
      pov::RadarCommand packet{};
      packet.command = reply;
      memcpy(packet.text, current.radarText, sizeof(packet.text));
      udp.write(reinterpret_cast<const uint8_t*>(&packet), sizeof(packet));
    } else {
      udp.write(reinterpret_cast<const uint8_t*>(&reply), sizeof(reply));
    }
    udp.endPacket();
  }
}

void writeEsc() {
  if (pwmReady && writtenPulse != drive.pulse) {
    ledcWrite(escPin, uint32_t(drive.pulse) * 16383 / 20000);
    writtenPulse = drive.pulse;
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(stopPin, INPUT_PULLUP);
  pwmReady = ledcAttach(escPin, 50, 14);
  writeEsc();
  if (!pwmReady) drive.stop("PWM_INIT");
  resetReason = esp_reset_reason();
  if (resetReason != ESP_RST_POWERON) drive.stop("RESET: POWER CYCLE");
  if (digitalRead(stopPin) == LOW) drive.stop("STOP");
  radioReady = startNetwork();
  if (!radioReady) {
    drive.stop("NETWORK_INIT");
    Serial.printf("NETWORK_INIT failed at %s\n", networkStage);
  }
  drive.entered = millis();
}

void loop() {
  const uint32_t now = millis();
  const uint16_t beforePulse = drive.pulse;
  if (digitalRead(stopPin) == LOW) {
    drive.stop("STOP");
    writeEsc();
  }
  while (Serial.available()) {
    const int ch = Serial.read();
    if (ch == 's' || ch == 'S') drive.stop("SERIAL_STOP");
    if (ch >= '0' && ch <= '9') selectScene(ch - '0');
    if (ch == 't' || ch == 'T') selectScene(pov::textScene);
  }
  const Controls current = controlSnapshot();
  if (current.stop) drive.stop("WEB_STOP");
  writeEsc();

  if (radioReady) receiveTelemetry(now, current);
  const bool online = haveTelemetry && now - lastTelemetryMs < motor::linkTimeoutMs;
  const bool hall = online && latest.periodUs && latest.medianUs;
  const motor::Reading reading{
      online, hall, latest.boot, latest.turn,
      hall ? 1000000000UL / latest.periodUs : 0,
      hall ? 1000000000UL / latest.medianUs : 0};
  drive.step(now, reading, false);
  writeEsc();

  Status s{stateName(), drive.reason, reading.milliHz, current.scene,
      online ? int(latest.activeScene) : -1, drive.pulse, online, hall};
  s.uptimeMs = now;
  if (haveTelemetry) {
    const uint32_t age = now - lastTelemetryMs;
    s.packetAgeMs = age > INT32_MAX ? INT32_MAX : int32_t(age);
    s.periodUs = latest.periodUs;
    s.medianUs = latest.medianUs;
    s.turn = latest.turn;
  }
  s.beforePulse = beforePulse;
  publishStatus(s);
  if (now - lastReportMs >= 1000) {
    lastReportMs = now;
    Serial.printf("STATE=%s HZ=%.2f PWM=%u LINK=%u HALL=%u SCENE=%d WIFI=%s RESET=%d%s %s\n", s.state,
                  s.milliHz / 1000.0, unsigned(s.pulse), unsigned(s.online),
                  unsigned(s.hall), s.active, networkStage, int(resetReason),
                  resetReason == ESP_RST_BROWNOUT ? " BROWNOUT" : "", s.reason);
  }
  delay(2);
}
