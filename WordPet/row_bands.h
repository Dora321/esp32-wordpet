#pragma once

#include <stdint.h>
#include <string.h>

constexpr int SCREEN_W = 160;
constexpr int SCREEN_H = 128;

struct RowBand { uint8_t first, last; };

struct RowBands {
  static constexpr uint8_t MAX = 8;
  RowBand ranges[SCREEN_H / 2]{};
  uint8_t count = 0, dirty = 0;
};

inline RowBands dirtyRows(const uint16_t* pixels, uint64_t (&previous)[SCREEN_H]) {
  RowBands bands;
  for (int y = 0; y < SCREEN_H; ++y) {
    const uint16_t* row = pixels + y * SCREEN_W;
    uint64_t hash = 0xCBF29CE484222325ULL;
    for (int x = 0; x < SCREEN_W; x += 2) {
      uint32_t pair;
      memcpy(&pair, row + x, sizeof(pair));
      hash = (hash ^ pair) * 0x100000001B3ULL;
    }
    if (hash == previous[y]) continue;
    previous[y] = hash;
    ++bands.dirty;
    const auto line = static_cast<uint8_t>(y);
    if (bands.count && bands.ranges[bands.count - 1].last + 1 == y) {
      bands.ranges[bands.count - 1].last = line;
    } else {
      bands.ranges[bands.count++] = {line, line};
    }
  }
  if (bands.dirty > 96) return bands;
  while (bands.count > RowBands::MAX) {
    int closest = 0, minGap = SCREEN_H;
    for (int i = 0; i + 1 < bands.count; ++i) {
      const int gap = bands.ranges[i + 1].first - bands.ranges[i].last;
      if (gap < minGap) {
        minGap = gap;
        closest = i;
      }
    }
    bands.ranges[closest].last = bands.ranges[closest + 1].last;
    --bands.count;
    for (int i = closest + 1; i < bands.count; ++i) bands.ranges[i] = bands.ranges[i + 1];
  }
  return bands;
}
