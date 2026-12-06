#pragma once
#include <Arduino.h>
#include "radar_font.h"

namespace radar {
constexpr int columns = 192, leds = 46, maxGlyphs = 32, maxTextBytes = 64;
struct Pixel { int8_t x, y; uint8_t icon; };
Pixel geometry[columns / 2][leds];
char lastText[maxTextBytes + 1]{};
uint8_t marquee[7][32 * 6]{};
int textWidth = 0;

constexpr char smile[9][10] = {
  "  yyyyy  ",
  " yyyyyyy ",
  "ykkkykkky",
  "ykykykyky",
  "yykyyykyy",
  "yymyyy my",
  " yymwwmy ",
  " yyyyyyy ",
  "  yyyyy  ",
};
constexpr uint8_t colors[][3] = {{0,0,0}, {38,191,255}, {6,8,10}, {10,53,125}, {215,228,255}};

void build() {
  for (int col = 0; col < columns / 2; ++col) {
    const float angle = (col + 0.5f) * 6.283185307f / columns;
    for (int led = 0; led < leds; ++led) {
      const float radius = (led - 22.5f) + (led < 23 ? -0.7f : 0.7f);
      const int x = lroundf(-radius * sinf(angle)), y = lroundf(-radius * cosf(angle));
      uint8_t icon = 0;
      for (const int cx : {-13, 0, 13}) {
        for (const int cy : {-12, -3, 6}) {
          if (abs(x - cx) > 4 || abs(y - cy) > 4) continue;
          switch (smile[y - cy + 4][x - cx + 4]) {
            case 'y': icon = 1; break;
            case 'k': icon = 2; break;
            case 'm': icon = 3; break;
            case 'w': icon = 4; break;
          }
        }
      }
      geometry[col][led] = {int8_t(x), int8_t(y), icon};
    }
  }
}

uint32_t nextCharacter(const char*& cursor) {
  const uint8_t first = uint8_t(*cursor++);
  if (first < 128) return first;
  int length = first < 0xc2 ? 0 : first < 0xe0 ? 1 : first < 0xf0 ? 2 : first <= 0xf4 ? 3 : 0;
  if (!length) return '?';
  uint32_t code = first & (0x7f >> (length + 1));
  while (length--) {
    const uint8_t next = uint8_t(*cursor);
    if ((next & 0xc0) != 0x80) return '?';
    ++cursor;
    code = code << 6 | (next & 0x3f);
  }
  return code;
}

bool setText(const char* text) {
  if (strcmp(lastText, text) == 0) return false;
  snprintf(lastText, sizeof(lastText), "%s", text);
  memset(marquee, 0, sizeof(marquee));
  textWidth = 0;
  while (*text && textWidth < maxGlyphs * 6) {
    uint32_t code = nextCharacter(text);
    if (code >= 'a' && code <= 'z') code -= 32;
    if (code >= 0x0430 && code <= 0x044f) code -= 32;
    if (code == 0x0451) code = 0x0401;
    const Glyph* glyph = &glyphs[1];
    for (const Glyph& candidate : glyphs) {
      if (candidate.code == code) { glyph = &candidate; break; }
    }
    for (int row = 0; row < 7; ++row) {
      for (int column = 0; column < 5; ++column) {
        marquee[row][textWidth + column] = (glyph->row[row] >> (4 - column)) & 1;
      }
    }
    textWidth += 6;
  }
  return true;
}

void draw(uint8_t* output, int angular, int actualColumns, uint32_t elapsedMs) {
  const int absolute = (2 * angular + 1) * columns / (2 * actualColumns);
  const int half = columns / 2;
  const int col = absolute % half;
  const bool reverse = absolute >= half;
  const int sweep = (elapsedMs % 2700) * columns / 2700;
  const int trail[2] = {(sweep + columns - absolute) % columns,
                        (sweep + columns + half - absolute) % columns};
  for (int i = 0; i < leds; ++i) {
    const int led = reverse ? leds - 1 - i : i;
    const Pixel& pixel = geometry[col][led];
    const int radius = abs(2 * led - (leds - 1)) / 2;
    const bool ring = radius == 6 || radius == 12 || radius == 18 || radius == 22;
    const int lag = trail[i < leds / 2];
    uint8_t* bgr = output + 5 + i * 4;
    bgr[0] = 0;
    bgr[1] = (ring ? 23 : 3) + (lag < 30 ? (30 - lag) * 4 : 0);
    bgr[2] = 0;
    if (pixel.icon) {
      const uint8_t scale = lag < 30 ? 255 : 172;
      for (int c = 0; c < 3; ++c) bgr[c] = colors[pixel.icon][c] * scale / 255;
    }
  }
}

void drawText(uint8_t* output, int angular, int actualColumns, uint32_t elapsedMs) {
  constexpr int window = 40;
  const int absolute = (2 * angular + 1) * columns / (2 * actualColumns);
  const int half = columns / 2;
  const int col = absolute % half;
  const bool reverse = absolute >= half;
  const int width = textWidth ? textWidth - 1 : 0;
  const int scroll = width <= window ? -(window - width) / 2
      : int(elapsedMs / 115 % (width + window)) - window;
  for (int i = 0; i < leds; ++i) {
    const Pixel& pixel = geometry[col][reverse ? leds - 1 - i : i];
    const int x = pixel.x + window / 2;
    const int y = pixel.y + 7;
    const int index = x + scroll;
    const bool on = x >= 0 && x < window && y >= 0 && y < 14 &&
                    index >= 0 && index < width && marquee[y / 2][index];
    uint8_t* bgr = output + 5 + i * 4;
    bgr[0] = on ? 255 : 0;
    bgr[1] = on ? 245 : 0;
    bgr[2] = on ? 194 : 0;
  }
}
}
