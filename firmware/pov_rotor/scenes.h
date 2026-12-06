#pragma once
#include <Arduino.h>
#include "src/assets/cheb.h"
#include "src/assets/dance.h"
#include "src/assets/fefm.h"
#include "src/assets/mfti.h"
#include "src/assets/nyan.h"
#include "src/assets/portrait.h"
#include "src/assets/sneeze.h"

namespace scenes {
constexpr int leds = 46;
constexpr uint16_t columns[] = {192, 192, 192, 192, 304, 320, 256, 304, 192, 160, 192};
constexpr uint32_t rates[] = {10000000, 10000000, 10000000, 10000000,
                             12000000, 10000000, 8000000, 12000000, 10000000, 10000000, 10000000};

constexpr uint8_t digits[10][5] = {
  {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,7,1,7}, {5,5,7,1,1},
  {7,4,7,1,7}, {7,4,7,5,7}, {7,1,2,2,2}, {7,5,7,5,7}, {7,5,7,1,7}
};
uint8_t clockGrid[96][leds];
uint8_t clockGlyphs[5] = {10, 10, 11, 10, 10};

struct Frame {
  uint8_t scene = 1;
  uint16_t index = 0;
  const uint16_t* colors = nullptr;
};

void buildClockGrid() {
  for (int col = 0; col < 96; ++col) {
    const float angle = (col + 0.5f) * 6.283185307f / 192;
    const float sinA = sinf(angle), cosA = cosf(angle);
    for (int led = 0; led < leds; ++led) {
      constexpr float pitch = 6.944f;
      const float axial = led < 23 ? -(5 + (22.5f - led) * pitch)
                                   : 5 + (led - 22.5f) * pitch;
      const float x = -axial * sinA, y = -axial * cosA;
      const float gx = x / 14.0f + 9.5f, gy = y / 18.0f + 2.5f;
      if (gx >= 0 && gx < 19 && gy >= 0 && gy < 5) {
        clockGrid[col][led] = 1 + int(gy) * 20 + int(gx);
      }
    }
  }
}

void updateClock(uint32_t seconds) {
  if (seconds == 0) {
    clockGlyphs[0] = clockGlyphs[1] = clockGlyphs[3] = clockGlyphs[4] = 10;
    return;
  }
  const uint32_t hour = (seconds / 3600) % 24;
  const uint32_t minute = (seconds / 60) % 60;
  clockGlyphs[0] = hour / 10; clockGlyphs[1] = hour % 10;
  clockGlyphs[3] = minute / 10; clockGlyphs[4] = minute % 10;
}

bool clockPixel(uint8_t code) {
  if (!code) return false;
  --code;
  const uint8_t row = code / 20, cell = code % 20, x = cell % 4;
  if (x == 3) return false;
  const uint8_t glyph = clockGlyphs[cell / 4];
  if (glyph == 11) return x == 1 && (row == 1 || row == 3);
  if (glyph == 10) return row == 2;
  return (digits[glyph][row] & (4 >> x)) != 0;
}

Frame chooseFrame(uint8_t scene, uint32_t elapsedMs) {
  switch (scene) {
    case 5: {
      constexpr size_t count = sizeof(sneeze::frameEndMs) / sizeof(sneeze::frameEndMs[0]);
      const uint32_t phase = (elapsedMs + elapsedMs / 4) % sneeze::frameEndMs[count - 1];
      uint16_t index = 0;
      while (phase >= sneeze::frameEndMs[index]) ++index;
      return {scene, index, sneeze::pixels[index]};
    }
    case 6: {
      constexpr uint32_t spin = cheb::framesPerScene * cheb::animationFrameMs;
      const uint32_t phase = elapsedMs % (2 * spin + 850);
      const uint16_t index = phase < 2 * spin ? phase / cheb::animationFrameMs : cheb::framesPerScene;
      return {scene, index, cheb::pixels[index]};
    }
    case 7: {
      constexpr uint32_t nyanDisplayFrameMs = 150;
      const uint16_t index = (elapsedMs / nyanDisplayFrameMs) % 16;
      return {scene, index, nyan::pixels[index]};
    }
    case 9: {
      constexpr size_t count = sizeof(dance::pixels) / sizeof(dance::pixels[0]);
      const uint16_t index = (elapsedMs % dance::loopMs) * count / dance::loopMs;
      return {scene, index, dance::pixels[index]};
    }
    default: return {scene, 0, nullptr};
  }
}

void prepareColumn(uint8_t* output, const Frame& frame, int column, int actualColumns) {
  const int native = columns[frame.scene];
  const int mapped = (2 * column + 1) * native / (2 * actualColumns);
  const int half = native / 2;
  const int col = mapped % half;
  const bool reverse = mapped >= half;
  const uint16_t* colors = frame.colors ? frame.colors + col * leds : nullptr;
  for (int i = 0; i < leds; ++i) {
    const int led = reverse ? leds - 1 - i : i;
    uint8_t* bgr = output + 5 + i * 4;
    if (colors) {
      const uint16_t rgb = colors[led];
      const uint8_t r = rgb >> 11, g = (rgb >> 5) & 63, b = rgb & 31;
      bgr[0] = (b << 3) | (b >> 2);
      bgr[1] = (g << 2) | (g >> 4);
      bgr[2] = (r << 3) | (r >> 2);
    } else if (frame.scene == 1) {
      const uint8_t level = mfti::pixels[col][led];
      bgr[0] = level;
      bgr[1] = (151 * level + 127) / 255;
      bgr[2] = 0;
    } else if (frame.scene == 3) {
      const uint8_t packed = fefm::pixels[col][led];
      const int gray = packed >> 4, turquoise = packed & 15;
      bgr[0] = (161 * gray + 209 * turquoise + 7) / 15;
      bgr[1] = (161 * gray + 212 * turquoise + 7) / 15;
      bgr[2] = (161 * gray + 7) / 15;
    } else {
      const uint8_t level = frame.scene == 2 ? (clockPixel(clockGrid[col][led]) ? 150 : 0)
                                             : portrait::pixels[col][led];
      bgr[0] = bgr[1] = bgr[2] = level;
    }
  }
}
}
