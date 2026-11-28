#include <Arduino.h>
#include <esp_system.h>

// ESP32-C3 stationary controller: ESC on GPIO6, active-low STOP on GPIO21.
constexpr uint8_t escPin = 6, stopPin = 21;
constexpr uint16_t idlePulseUs = 1000;
constexpr uint16_t runPulseUs = 1220;  // Uncalibrated PWM cap; the stationary board has no tachometer.
constexpr uint32_t armMs = 5000, rampMs = 100;
constexpr uint16_t rampStepUs = 5;

enum class MotorState { Waiting, Running, Stopped };
MotorState state = MotorState::Stopped;
bool escReady = false;
uint32_t armedAt = 0, lastRampAt = 0;
uint16_t pulseUs = idlePulseUs;

void writePulse(uint16_t us) {
  pulseUs = us;
  if (escReady) ledcWrite(escPin, uint32_t(us) * 16383 / 20000);
}

void stopMotor(const char* reason) {
  state = MotorState::Stopped;
  writePulse(idlePulseUs);
  Serial.printf("STOP %s PWM=%u us\n", reason, static_cast<unsigned>(pulseUs));
}

void setup() {
  Serial.begin(115200);
  pinMode(stopPin, INPUT_PULLUP);
  escReady = ledcAttach(escPin, 50, 14);
  writePulse(idlePulseUs);
  if (!escReady) {
    Serial.println("START BLOCKED: ESC PWM init failed");
    return;
  }
  const esp_reset_reason_t resetReason = esp_reset_reason();
  if (resetReason != ESP_RST_POWERON) {
    Serial.printf("START BLOCKED: reset reason=%d; power cycle required\n", static_cast<int>(resetReason));
    return;
  }
  armedAt = millis();
  state = MotorState::Waiting;
  Serial.printf("ESC=1 MODE=FIXED_PWM TARGET_PWM=%u us AUTOSTART_MS=%lu; s=stop, ?=status\n",
                static_cast<unsigned>(runPulseUs), static_cast<unsigned long>(armMs));
}

void loop() {
  const uint32_t now = millis();
  const bool stopPressed = digitalRead(stopPin) == LOW;
  if (stopPressed && state != MotorState::Stopped) stopMotor("button");
  while (Serial.available()) {
    const char command = Serial.read();
    if (command == 's') stopMotor("serial");
    if (command == '?') {
      Serial.printf("ESC=%u MODE=FIXED_PWM PWM=%u TARGET_PWM=%u WAIT=%u RUN=%u STOP=%u\n",
                    static_cast<unsigned>(escReady), static_cast<unsigned>(pulseUs),
                    static_cast<unsigned>(runPulseUs), state == MotorState::Waiting,
                    state == MotorState::Running, stopPressed);
    }
  }
  if (state == MotorState::Waiting && now - armedAt >= armMs) {
    state = MotorState::Running;
    lastRampAt = now;
    Serial.printf("RUN target PWM=%u us\n", static_cast<unsigned>(runPulseUs));
  }
  if (state == MotorState::Running && pulseUs < runPulseUs && now - lastRampAt >= rampMs) {
    lastRampAt = now;
    writePulse(min<uint16_t>(runPulseUs, pulseUs + rampStepUs));
  }
}
