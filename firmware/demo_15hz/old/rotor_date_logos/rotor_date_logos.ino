#include <Arduino.h>
#include <SPI.h>
#include <cstring>
#include "mfti_logo_192.h"
#include "fefm_logo_192.h"
#include "nyan_frames_192.h"
#include "rotor_telemetry.h"

// ESP32-C3 rotor: APA102 on GPIO4/5, Hall index on GPIO7.
constexpr uint8_t DATA_PIN=4, CLOCK_PIN=5, HALL_PIN=7;
constexpr int ledsPerHalf = 23;
constexpr int LEDS = 2 * ledsPerHalf, COLUMNS = 192, BRIGHTNESS = 8;
constexpr uint32_t SPI_HZ = 10000000, TIMEOUT_US = 250000;
constexpr float PI_F=3.14159265358979323846f;
constexpr char dateText[] = "28.11";
constexpr char yearText[] = "2026";
constexpr const char* pages[] = {dateText, yearText, "MFTI", "FEFM", "NYAN"};
constexpr int pageCount = sizeof(pages) / sizeof(pages[0]);
constexpr int mftiPage = 2;
constexpr int fefmPage = 3;
constexpr int nyanPage = pageCount - 1;
constexpr size_t nyanFrameCount = sizeof(nyanFrames) / sizeof(nyanFrames[0]);
static_assert(sizeof(logoCoverage) == COLUMNS / 2 * LEDS, "MFTI table must match the rotor grid");
static_assert(sizeof(fefmCoverage) == COLUMNS / 2 * LEDS, "FEFM table must match the rotor grid");
static_assert(sizeof(nyanFrames[0]) / sizeof(uint16_t) == COLUMNS / 2 * LEDS,
              "Animation frames must match the rotor grid");
constexpr uint32_t pageDurationMs = 3000;
constexpr float ledPitch = 6.944f;
constexpr float angularStep = 2 * PI_F / COLUMNS;
constexpr size_t frameBytes = 4 + LEDS * 4 + 8;
constexpr int columnOptions[] = {COLUMNS, 160, 128, 96, 64};
constexpr uint32_t columnMarginUs = 25, upgradeMarginUs = 8;
SPIClass strip(FSPI);
portMUX_TYPE hallMux=portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t lastHall=0, hallPeriod=0;
volatile uint32_t rejectedHallEdges = 0;
volatile bool hallEdge=false;
uint32_t lastDiagnosticMs=0;
uint32_t skippedColumns = 0;
uint16_t previousColumn=UINT16_MAX;
int activeColumns = 64;
uint32_t transferUs = 0;
int activePage = 0;
size_t activeNyanFrame = 0;
uint8_t frames[nyanPage][COLUMNS][frameBytes];
uint8_t darkFrame[frameBytes];
uint8_t nyanColumn[frameBytes];

// Five rows per digit, bit 2 is the left column.
constexpr uint8_t digits[10][5] = {
  {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7},
  {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7},
  {7, 4, 7, 5, 7}, {7, 1, 2, 2, 2}, {7, 5, 7, 5, 7},
  {7, 5, 7, 1, 7}
};

void IRAM_ATTR onHall() {
  uint32_t t=micros();
  portENTER_CRITICAL_ISR(&hallMux);
  const uint32_t sinceAccepted = t - lastHall;
  if (lastHall && sinceAccepted < hallMinPeriodUs) {
    ++rejectedHallEdges;
  } else {
    if (lastHall) hallPeriod = sinceAccepted;
    lastHall = t;
    hallEdge = true;
  }
  portEXIT_CRITICAL_ISR(&hallMux);
}

bool datePixel(float x, float y, const char* text, int length) {
  constexpr float pixelWidth = 14.0f;
  constexpr float pixelHeight = 18.0f;
  constexpr int rows = 5;
  const int width = 4 * length - 1;
  const float column = x / pixelWidth + width * 0.5f;
  const float yFromTop = y + rows * pixelHeight * 0.5f;
  if (column < 0 || column >= width || yFromTop < 0 || yFromTop >= rows * pixelHeight) return false;
  const int cell = static_cast<int>(column);
  const int glyphColumn = cell % 4;
  if (glyphColumn == 3) return false;
  const int row = static_cast<int>(yFromTop / pixelHeight);
  const char glyph = text[cell / 4];
  if (glyph == '.') return glyphColumn == 1 && row == rows - 1;
  return (digits[glyph - '0'][row] & (4 >> glyphColumn)) != 0;
}

bool frontViewPixel(float x, float y, const char* text, int length) {
  // Correct for the clockwise quarter-turn and the mirrored text on the front.
  return datePixel(-y, -x, text, length);
}

void buildFrames() {
  for (int led = 0; led < LEDS; ++led) darkFrame[4 + led * 4] = 0xe0 | BRIGHTNESS;
  memset(darkFrame + 4 + LEDS * 4, 0xff, 8);
  memcpy(nyanColumn, darkFrame, frameBytes);
  for (int page = 0; page < mftiPage; ++page) {
    const char* text = pages[page];
    const int length = strlen(text);
    for (int column = 0; column < COLUMNS; ++column) {
      uint8_t* frame = frames[page][column];
      memcpy(frame, darkFrame, frameBytes);
      const float angleA = (column + 0.25f) * angularStep;
      const float angleB = (column + 0.75f) * angularStep;
      const float cosA = cosf(angleA), sinA = sinf(angleA);
      const float cosB = cosf(angleB), sinB = sinf(angleB);
      for (int led = 0; led < LEDS; ++led) {
        const float axial = (led < ledsPerHalf)
            ? -(5.0f + (ledsPerHalf - led - 0.5f) * ledPitch)
            :  (5.0f + (led - ledsPerHalf + 0.5f) * ledPitch);
        const float a = axial - ledPitch * 0.25f;
        const float b = axial + ledPitch * 0.25f;
        // Average the glyph coverage over four points in the swept LED cell.
        const int coverage = frontViewPixel(a * cosA, a * sinA, text, length)
                           + frontViewPixel(b * cosA, b * sinA, text, length)
                           + frontViewPixel(a * cosB, a * sinB, text, length)
                           + frontViewPixel(b * cosB, b * sinB, text, length);
        memset(frame + 5 + led * 4, (150 * coverage + 2) / 4, 3);
      }
    }
  }
  for (int column = 0; column < COLUMNS; ++column) {
    uint8_t* mftiFrame = frames[mftiPage][column];
    uint8_t* fefmFrame = frames[fefmPage][column];
    memcpy(mftiFrame, darkFrame, frameBytes);
    memcpy(fefmFrame, darkFrame, frameBytes);
    const int halfColumn = column % (COLUMNS / 2);
    for (int led = 0; led < LEDS; ++led) {
      const int index = column < COLUMNS / 2 ? led : LEDS - 1 - led;
      const int bgr = 5 + led * 4;
      const uint8_t level = logoCoverage[halfColumn][index];
      mftiFrame[bgr] = level;
      mftiFrame[bgr + 1] = (151 * level + 127) / 255;

      const uint8_t packed = fefmCoverage[halfColumn][index];
      const int gray = packed >> 4;
      const int turquoise = packed & 0x0f;
      fefmFrame[bgr] = (161 * gray + 209 * turquoise + 7) / 15;
      fefmFrame[bgr + 1] = (161 * gray + 212 * turquoise + 7) / 15;
      fefmFrame[bgr + 2] = (161 * gray + 7) / 15;
    }
  }
}

void sendColumn(int column) {
  uint8_t* output = darkFrame;
  if (column >= 0 && activePage == nyanPage) {
    const auto* colors = nyanFrames[activeNyanFrame] + (column % (COLUMNS / 2)) * LEDS;
    for (int led = 0; led < LEDS; ++led) {
      const int index = column < COLUMNS / 2 ? led : LEDS - 1 - led;
      const uint16_t rgb = colors[index];
      const uint8_t blue = rgb & 0x1f;
      const uint8_t green = (rgb >> 5) & 0x3f;
      const uint8_t red = rgb >> 11;
      const int bgr = 5 + led * 4;
      nyanColumn[bgr] = (blue << 3) | (blue >> 2);
      nyanColumn[bgr + 1] = (green << 2) | (green >> 4);
      nyanColumn[bgr + 2] = (red << 3) | (red >> 2);
    }
    output = nyanColumn;
  } else if (column >= 0) {
    output = frames[activePage][column];
  }
  strip.beginTransaction(SPISettings(SPI_HZ, MSBFIRST, SPI_MODE0));
  strip.writeBytes(output, frameBytes);
  strip.endTransaction();
}

void setup() {
  Serial.begin(115200);
  strip.begin(CLOCK_PIN, -1, DATA_PIN, -1);
  buildFrames();
  sendColumn(-1);
  for (int sample = 0; sample < 6; ++sample) {
    const uint32_t startUs = micros();
    sendColumn(-1);
    const uint32_t measuredUs = micros() - startUs;
    transferUs = max(transferUs, measuredUs);
  }
  rotorTelemetry::begin();
  pinMode(HALL_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(HALL_PIN), onHall, FALLING);
}

void loop() {
  uint32_t last, period, rejected;
  bool edge;
  portENTER_CRITICAL(&hallMux);
  last=lastHall;period=hallPeriod;edge=hallEdge;hallEdge=false;
  rejected = rejectedHallEdges;
  rejectedHallEdges = 0;
  portEXIT_CRITICAL(&hallMux);
  const uint32_t nowUs = micros();
  uint32_t elapsed=nowUs-last;
  if (edge) rotorTelemetry::onTurn(last, period);
  rotorTelemetry::countRejected(rejected);
  rotorTelemetry::checkStopped(nowUs);
  if (Serial && millis() - lastDiagnosticMs >= 2000) {
    lastDiagnosticMs = millis();
    const uint32_t rpm = last && period && elapsed <= TIMEOUT_US ? 60000000UL / period : 0;
    Serial.printf("PAGE=%s RPM=%lu LEDS=%d SPI=%lu COLUMNS=%d SKIPPED=%lu SPI_US=%lu\n",
                  pages[activePage], (unsigned long)rpm, LEDS,
                  (unsigned long)SPI_HZ, activeColumns, (unsigned long)skippedColumns,
                  static_cast<unsigned long>(transferUs));
    skippedColumns = 0;
  }
  if(!last || !period || elapsed>TIMEOUT_US) {
    if(previousColumn!=UINT16_MAX){sendColumn(-1);previousColumn=UINT16_MAX;}
    return;
  }
  if (edge) {
    int nextColumns = columnOptions[sizeof(columnOptions) / sizeof(columnOptions[0]) - 1];
    for (const int columns : columnOptions) {
      const uint32_t margin = columnMarginUs + (columns > activeColumns ? upgradeMarginUs : 0);
      if (period / columns >= transferUs + margin) {
        nextColumns = columns;
        break;
      }
    }
    activeColumns = nextColumns;
    const uint32_t nowMs = millis();
    activePage = (nowMs / pageDurationMs) % pageCount;
    if (activePage == nyanPage) {
      activeNyanFrame = (nowMs % pageDurationMs / nyanFrameMs) % nyanFrameCount;
    }
  }
  const int phase = activeColumns / 8;
  const int col = (static_cast<uint64_t>(elapsed) * activeColumns / period + phase) % activeColumns;
  if (edge || col != previousColumn) {
    if (!edge && previousColumn != UINT16_MAX) {
      const int advance = (col + activeColumns - previousColumn) % activeColumns;
      skippedColumns += advance - 1;
    }
    const int sourceColumn = (2 * col + 1) * COLUMNS / (2 * activeColumns);
    sendColumn(sourceColumn);
    previousColumn = col;
  }
}
