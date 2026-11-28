#include <Arduino.h>
#include <SPI.h>
#include <cstring>
#include "cheburek_frames.h"
#include "rotor_telemetry.h"

constexpr uint8_t dataPin = 4, clockPin = 5, hallPin = 7;
constexpr int ledCount = 46;
constexpr uint8_t brightness = 8;
constexpr uint32_t spiHz = 8000000, hallTimeoutUs = 250000;
constexpr uint32_t spinMs = framesPerScene * animationFrameMs;
constexpr uint32_t revealHoldMs = 850;
constexpr uint32_t cycleMs = 2 * spinMs + revealHoldMs;
constexpr int columnOptions[] = {sourceColumns, 224, 192, 160, 128, 96, 64};
constexpr size_t frameSize = 4 + 4 * ledCount + 8;
static_assert(sizeof(animationFrames) / sizeof(animationFrames[0]) == 2 * framesPerScene);
static_assert(sizeof(animationFrames[0]) / sizeof(uint16_t) == sourceColumns / 2 * ledCount);

SPIClass strip(FSPI);
portMUX_TYPE hallMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t lastHallUs = 0, periodUs = 0, rejectedHallEdges = 0;
volatile bool newTurn = false;
uint8_t darkFrame[frameSize], ledFrame[frameSize];
uint32_t columnUs = 0, showStartedMs = 0, lastReportMs = 0, skipped = 0;
bool showStarted = false;
int activeColumns = 0, previousColumn = -1;
size_t activeFrame = 0;

void IRAM_ATTR onHall() {
  const uint32_t nowUs = micros();
  portENTER_CRITICAL_ISR(&hallMux);
  const uint32_t elapsed = nowUs - lastHallUs;
  if (lastHallUs && elapsed < hallMinPeriodUs) {
    ++rejectedHallEdges;
  } else {
    periodUs = lastHallUs && elapsed <= hallTimeoutUs ? elapsed : 0;
    lastHallUs = nowUs;
    newTurn = true;
  }
  portEXIT_CRITICAL_ISR(&hallMux);
}

void writeFrame(uint8_t* frame) {
  strip.beginTransaction(SPISettings(spiHz, MSBFIRST, SPI_MODE0));
  strip.writeBytes(frame, frameSize);
  strip.endTransaction();
}

void prepareColumn(int column, int columns) {
  const int halfTurn = columns / 2;
  const size_t sourceColumn = (2 * (column % halfTurn) + 1) * (sourceColumns / 2) / (2 * halfTurn);
  const uint16_t* colors = animationFrames[activeFrame] + sourceColumn * ledCount;
  for (int led = 0; led < ledCount; ++led) {
    const int index = column < halfTurn ? led : ledCount - 1 - led;
    const uint16_t rgb = colors[index];
    const uint8_t red = rgb >> 11, green = (rgb >> 5) & 63, blue = rgb & 31;
    const int bgr = 5 + led * 4;
    ledFrame[bgr] = (blue << 3) | (blue >> 2);
    ledFrame[bgr + 1] = (green << 2) | (green >> 4);
    ledFrame[bgr + 2] = (red << 3) | (red >> 2);
  }
}

void chooseGrid(uint32_t turnUs) {
  for (const int columns : columnOptions) {
    const uint32_t marginUs = 12 + (columns > activeColumns ? 6 : 0);
    if (turnUs / columns >= columnUs + marginUs) {
      activeColumns = columns;
      return;
    }
  }
  activeColumns = 0;
}

void setup() {
  Serial.begin(115200);
  Serial.println("POV: CHEBUREK text and pastry animation");
  strip.begin(clockPin, -1, dataPin, -1);
  for (int led = 0; led < ledCount; ++led) darkFrame[4 + led * 4] = 0xe0 | brightness;
  memset(darkFrame + 4 + ledCount * 4, 0xff, 8);
  memcpy(ledFrame, darkFrame, frameSize);
  writeFrame(darkFrame);
  for (int i = 0; i < 6; ++i) {
    const uint32_t startUs = micros();
    prepareColumn(i * sourceColumns / 6, sourceColumns);
    writeFrame(darkFrame);
    const uint32_t measuredUs = micros() - startUs;
    if (measuredUs > columnUs) columnUs = measuredUs;
  }
  rotorTelemetry::begin();
  pinMode(hallPin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(hallPin), onHall, FALLING);
}

void loop() {
  uint32_t last, period, rejected;
  bool edge;
  portENTER_CRITICAL(&hallMux);
  last = lastHallUs;
  period = periodUs;
  edge = newTurn;
  newTurn = false;
  rejected = rejectedHallEdges;
  rejectedHallEdges = 0;
  portEXIT_CRITICAL(&hallMux);

  const uint32_t nowUs = micros(), nowMs = millis();
  if (edge) rotorTelemetry::onTurn(last, period);
  rotorTelemetry::countRejected(rejected);
  rotorTelemetry::checkStopped(nowUs);
  const uint32_t elapsed = nowUs - last;
  const bool synced = last && period && elapsed <= hallTimeoutUs;
  if (synced && edge) {
    chooseGrid(period);
    if (!showStarted) {
      showStartedMs = nowMs;
      showStarted = true;
    }
    const uint32_t phaseMs = (nowMs - showStartedMs) % cycleMs;
    activeFrame = phaseMs < 2 * spinMs ? phaseMs / animationFrameMs : framesPerScene;
  }

  if (synced && activeColumns) {
    const int phase = activeColumns / 8;
    const int column = (static_cast<uint64_t>(elapsed) * activeColumns / period + phase) % activeColumns;
    if (edge || column != previousColumn) {
      if (!edge && previousColumn >= 0) {
        skipped += (column + activeColumns - previousColumn) % activeColumns - 1;
      }
      prepareColumn(column, activeColumns);
      writeFrame(ledFrame);
      previousColumn = column;
    }
  } else if (previousColumn >= 0) {
    writeFrame(darkFrame);
    previousColumn = -1;
  }

  if (Serial && nowMs - lastReportMs >= 2000) {
    lastReportMs = nowMs;
    Serial.printf("%s RPM=%lu COLUMNS=%d SKIPPED=%lu COLUMN_US=%lu FRAME=%u SYNC=%u\n",
                  activeFrame < framesPerScene ? "TITLE" : "CHEBUREK",
                  synced ? static_cast<unsigned long>(60000000UL / period) : 0UL, activeColumns,
                  static_cast<unsigned long>(skipped), static_cast<unsigned long>(columnUs),
                  static_cast<unsigned>(activeFrame), static_cast<unsigned>(synced));
    skipped = 0;
  }
}
