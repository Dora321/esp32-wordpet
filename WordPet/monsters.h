#pragma once
#include "display_st7735.h"

inline constexpr uint16_t NEMESIS_COLOR = rgb565(235, 86, 195);

inline void drawWordMonster(DisplayST7735& d, int x, int y, const char* wordEn,
                            uint8_t posId, uint8_t hp, uint8_t maxHp,
                            bool hurtFlash, bool tamed, uint32_t nowMs, int scale = 2,
                            uint8_t rarity = 0, bool isNemesis = false) {
  if (scale <= 0) return;
  uint32_t hash = 2166136261u;
  for (const char* p = wordEn; p && *p; ++p) {
    hash = (hash ^ static_cast<uint8_t>(*p)) * 16777619u;
  }

  struct Palette { uint16_t body, shade, accent; };
  static constexpr Palette Palettes[] = {
    {rgb565(224, 156, 78),  rgb565(151, 98, 57),  rgb565(255, 221, 146)},
    {rgb565(239, 103, 82),  rgb565(160, 64, 70),  rgb565(255, 188, 128)},
    {rgb565(93, 192, 230),  rgb565(47, 117, 160), rgb565(172, 247, 248)},
    {rgb565(84, 197, 150),  rgb565(43, 125, 101), rgb565(174, 250, 191)},
    {rgb565(170, 134, 217), rgb565(100, 74, 151), rgb565(227, 194, 255)},
    {rgb565(146, 234, 242), rgb565(63, 153, 171), Col::WHITE},
    {Col::GOLD, rgb565(185, 113, 29), Col::CREAM}
  };
  const Palette& pal = Palettes[rarity == 2 ? 6 : rarity == 1 ? 5 : posId < 4 ? posId : 4];
  const uint16_t outline = rgb565(38, 31, 49);
  const uint16_t body = hurtFlash ? Col::CREAM : pal.body;

  // Each bit is one column of the left half (bit 5 touches the mirror seam).
  const uint8_t ear = 1u << (2 + (hash & 1));
  uint8_t half[10] = {
    0, 0, ear, 0x3C, 0x3C, 0x3C, 0x3C, 0x3C, 0x04, 0
  };
  half[2] |= (hash & 2) ? 0x20 : 0;
  half[3] |= (hash & 4) ? 0x02 : 0;
  half[4] |= (hash & 8) ? 0x02 : 0;
  half[5] |= (hash & 16) ? 0x02 : 0;
  half[6] |= (hash & 32) ? 0x02 : 0;
  half[7] |= (hash & 64) ? 0x02 : 0;
  half[8] |= (hash & 128) ? 0x08 : 0;

  if (hurtFlash) x += 2;
  y -= ((nowMs / 380 + (hash >> 8)) & 1) ? 1 : 0;
  auto putPair = [&](int c, int r, uint16_t color) {
    d.fillRect(x + c * scale, y + r * scale, scale, scale, color);
    d.fillRect(x + (11 - c) * scale, y + r * scale, scale, scale, color);
  };

  for (int r = 1; r < 10; ++r) {
    uint8_t filled = half[r];
    uint8_t edge = (filled << 1) | (filled >> 1) | half[r - 1];
    if (r < 9) edge |= half[r + 1];
    for (int c = 0; c < 6; ++c) {
      uint8_t bit = 1u << c;
      if (filled & bit) {
        uint16_t color = r >= 7 && !hurtFlash ? pal.shade : body;
        putPair(c, r, color);
      } else if (edge & bit) {
        putPair(c, r, outline);
      }
    }
  }

  // Keep the eyes and cheeks in the connected core across every silhouette.
  const uint16_t glow = hurtFlash ? Col::WHITE : pal.accent;
  putPair((hash & 256) ? 4 : 5, 3, glow);
  putPair(2, 6, maxHp && hp <= maxHp / 2 && !tamed && !hurtFlash ? pal.shade : glow);
  if (hurtFlash) {
    putPair(2, 4, outline);
    putPair(3, 5, outline);
    putPair(2, 6, outline);
  } else if (tamed) {
    putPair(2, 5, outline);
    putPair(3, 4, outline);
    putPair(4, 5, outline);
  } else {
    putPair(3, 4, glow);
    putPair(4, 4, outline);
    putPair(3, 5, outline);
    putPair(4, 5, glow);
  }
  putPair(5, 6, outline);
  if (rarity) {
    const int frame = nowMs / 160 % 4;
    for (int i = 0; i < 2; ++i) {
      const int sx = x + (i ? 11 : 1) * scale;
      const int sy = y + (2 + (frame + i * 2) % 4 * 2) * scale;
      d.hline(sx - 1, sy, 3, pal.accent);
      d.vline(sx, sy - 1, 3, rarity == 2 ? Col::GOLD : pal.accent);
    }
    if (rarity == 2) {
      d.fillRect(x + 4 * scale, y + scale, 4 * scale, scale, Col::GOLD);
      for (int c = 4; c < 8; ++c) if (c != 5) d.fillRect(x + c * scale, y, scale, scale, Col::GOLD);
    }
  }
  if (isNemesis) {
    putPair(1, 0, NEMESIS_COLOR);
    putPair(1, 1, NEMESIS_COLOR);
    putPair(2, 1, NEMESIS_COLOR);
    putPair(2, 2, NEMESIS_COLOR);
    putPair(3, 2, rgb565(176, 54, 142));
  }
}

inline void drawMonsterHpBar(DisplayST7735& d, int x, int y, uint8_t hp, uint8_t maxHp,
                             bool isNemesis = false) {
  if (!maxHp) return;
  // Up to six pips fit under the 24px monster. Larger totals share the pips.
  int pips = maxHp < 6 ? maxHp : 6;
  int remaining = hp < maxHp ? hp : maxHp;
  int filled = (remaining * pips + maxHp - 1) / maxHp;
  for (int i = 0; i < pips; ++i) {
    uint16_t color = i < filled ? Col::RED : rgb565(62, 43, 61);
    d.fillRect(x + i * 4, y, 3, 3, color);
  }
  if (isNemesis) d.roundRect(x - 2, y - 2, pips * 4 + 3, 7, NEMESIS_COLOR);
}
