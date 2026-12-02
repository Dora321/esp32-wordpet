#pragma once
#include "sprites.h"

namespace WordPetArt {
constexpr uint16_t Ink = rgb565(48, 36, 48);
constexpr uint16_t WoodDark = rgb565(95, 61, 52);
constexpr uint16_t Wood = rgb565(164, 106, 68);
constexpr uint16_t Wheat = rgb565(232, 177, 108);

inline void sparkle(DisplayST7735& d, int x, int y, uint16_t color) {
  d.hline(x - 1, y, 3, color);
  d.vline(x, y - 1, 3, color);
}
}

namespace WordPetArt {
constexpr const char* Accessories[][6] = {
  {"........", "KK....KK", "KRRKKRRK", "KRRRPRRK", "KRRKKRRK", ".KK..KK."},
  {"...Y....", "...Y....", ".YYYYY..", "..YYY...", "..Y.Y...", ".K...K.."},
  {"..........", ".KK...KK..", "KK.KKK.KK.", ".K.K.K.K..", "..KK.KK...", ".........."},
  {".KKKKKKK..", ".RRRRRKK..", "KRRRRK.K..", "KRWRRK.K..", "KRWRK..K..", "KKKK......"},
  {"..........", ".Y...Y..Y.", ".KY.YY.YK.", ".KYYYYYYK.", ".KYRYRYK..", "..KKKKK..."},
  {"..........", "...KKKK...", "..KOOOOK..", "..KOWOOK..", ".KKKKKKKK.", ".OOOOOOOO."},
  {"..........", "KKKKKKKK..", "KRRRRRRKK.", ".KKKKKRRK.", ".....KRRK.", ".....KRKK."},
  {"....YY....", "..YYWWYY..", ".YW....WY.", "..YYYYYY..", "..........", ".........."},
  {"..........", ".KKKKKKKK.", ".KRRRRRRK.", "...KYYK...", "..KYYYYK..", "...KYYK..."},
  {"..........", ".KK....KK.", ".KPKKKKPK.", ".KPPPPPPK.", ".KPPKKPPK.", "..KK..KK.."},
  {"...KKK....", ".KKHHHKK..", "KHHHHHHHK.", ".KKHHHKKY.", "...KKK..Y.", "........Y."},
  {"W........W", "WW......WW", "GWW....WWG", ".GG....GG.", "..G....G..", "...Y..Y..."}
};
constexpr uint8_t AccessoryWidths[] = {8, 8, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10};
struct Anchor { int8_t x, y; };
constexpr Anchor AccessoryAnchors[][3] = {
  {{-4, 10}, {-4, 11}, {-4, 12}}, // Neck
  {{ 2,  0}, { 2, -2}, { 2, -3}}, // Hair clip
  {{-5,  5}, {-5,  5}, {-5,  6}}, // Glasses
  {{ 3, 10}, { 3, 10}, { 3, 11}}, // Cape
  {{-5, -3}, {-5, -4}, {-5, -4}},
  {{-5, -3}, {-5, -4}, {-5, -4}},
  {{-5, 10}, {-5, 11}, {-5, 12}},
  {{-5, -4}, {-5, -5}, {-5, -5}},
  {{-5, 10}, {-5, 11}, {-5, 12}},
  {{-5, -1}, {-5, -2}, {-5, -3}},
  {{-5, -3}, {-5, -4}, {-5, -4}},
  {{ 4,  8}, { 4,  8}, { 4,  9}},
};

inline void drawGrowingEgg(DisplayST7735& d, int cx, int baseY, uint8_t progress, uint32_t now, int scale) {
  const uint8_t shake = (now / 90) % 30;
  const int tilt = progress && shake < 6 ? (shake % 2 ? 2 : -2) : 0;
  const int x = cx - 8 * scale + tilt, y = baseY - 16 * scale;
  d.fillRoundRect(cx - 6 * scale, baseY - 2, 12 * scale, 4, Col::DARK_GREEN);
  drawPixelArt(d, x, y, SPR_EGG, 16, 16, scale, 0);
  const auto line = [&](int x0, int y0, int x1, int y1) {
    d.drawLine(x + x0 * scale, y + y0 * scale, x + x1 * scale, y + y1 * scale, Ink);
  };
  d.fillRect(x + 3 * scale, y + 6 * scale, 8 * scale, 2 * scale, spriteColor('W', 0));
  if (progress >= 60) {
    line(2, 5, 4, 6);
    line(4, 6, 5, 4);
    line(5, 4, 7, 5);
  }
  if (progress >= 90) {
    line(7, 9, 9, 8);
    line(9, 8, 10, 9);
    line(10, 9, 14, 7);
    if ((now / 180) % 19 < 5) {
      const int height = (now / 180) % 19 == 4 ? 1 : scale;
      d.fillRect(x + 6 * scale, y + 7 * scale, scale, height, Ink);
      d.fillRect(x + 9 * scale, y + 7 * scale, scale, height, Ink);
    }
  }
}
} // namespace WordPetArt

inline void drawPetWithBranch(DisplayST7735& d, int cx, int baseY, uint8_t stage,
                              uint8_t branch, PetMoodAnim anim, uint32_t nowMs, int scale = 2,
                              uint8_t egg = 0, const uint8_t* worn = nullptr, uint8_t skin = 0) {
  if (scale <= 0) return;
  if (!stage) { WordPetArt::drawGrowingEgg(d, cx, baseY, egg, nowMs, scale); return; }
  const bool customHat = worn && worn[0] && worn[0] != 3;
  drawPet(d, cx, baseY, encodePetStage(stage, skin), anim, nowMs, scale, !customHat);

  int bob, tilt;
  petMotion(stage, anim, nowMs, bob, tilt);
  const int x = cx + tilt;
  const int y = baseY - 18 * scale + bob;
  const int twinkle = (nowMs / 170) % 4;
  if (stage >= 2 && branch == 1) {
    static const char* const book[] = {
      "KKK.KKK", "KWWKWWK", "KOWKWOK", "KWWKWWK", ".KKKKK."
    };
    drawPixelArt(d, x - 4 * scale, y + 12 * scale, book, 7, 5, scale, 1);
    d.fillRect(x + 3 * scale, y + 5 * scale, scale, scale, Col::WHITE);
    WordPetArt::sparkle(d, x - 9 * scale - 3, y + 5 * scale - twinkle, Col::YELLOW);
  } else if (stage >= 2 && branch == 2) {
    static const char* const bolt[] = {
      "...KK", "..KYK", ".KYK.", "KYYYK", ".KYK.", ".KK.."
    };
    drawPixelArt(d, x - 2 * scale, y - (stage >= 3 ? 5 : 4) * scale, bolt, 5, 6, scale, stage);
    WordPetArt::sparkle(d, x + 9 * scale + 2 + twinkle, y + 5 * scale - twinkle, Col::CYAN);
    d.pixel(x - 9 * scale - 2, y + 9 * scale + twinkle, Col::WHITE);
  } else if (stage >= 2 && branch == 3) {
    const int shieldX = x - 3 * scale, shieldY = y + 12 * scale;
    d.fillRect(x - 7 * scale, y + 11 * scale, 2 * scale, 5 * scale, Col::DARK_GREEN);
    d.fillRect(x - 8 * scale, y + 14 * scale, scale, 2 * scale, Col::GREEN);
    d.fillRect(x + 5 * scale, y + 11 * scale, 2 * scale, 5 * scale, Col::DARK_GREEN);
    d.fillRect(x + 7 * scale, y + 14 * scale, scale, 2 * scale, Col::GREEN);
    d.fillRect(shieldX, shieldY, 6 * scale, 3 * scale, Col::DARK_GREEN);
    d.fillRect(shieldX + scale, shieldY + 3 * scale, 4 * scale, scale, Col::DARK_GREEN);
    d.fillRect(shieldX + 2 * scale, shieldY + 4 * scale, 2 * scale, scale, Col::DARK_GREEN);
    d.fillRect(shieldX + scale, shieldY + scale, 4 * scale, scale, Col::GREEN);
    d.fillRect(shieldX + 2 * scale, shieldY + 2 * scale, 2 * scale, 2 * scale, Col::GREEN);
    WordPetArt::sparkle(d, x - 9 * scale - 2, y + 10 * scale - twinkle, Col::CREAM);
  }
  if (worn) {
    for (int slot = 1; slot >= 0; --slot) {
      const uint8_t id = worn[slot];
      if (!id || id > 12) continue;
      const auto anchor = WordPetArt::AccessoryAnchors[id - 1][std::min<int>(3, stage) - 1];
      drawPixelArt(d, x + anchor.x * scale, y + anchor.y * scale, WordPetArt::Accessories[id - 1],
                   WordPetArt::AccessoryWidths[id - 1], 6, scale, stage);
    }
  }

}

inline void drawRoomDecorations(DisplayST7735& d, uint8_t decoMask, int grassY,
                                uint32_t nowMs, bool isNight) {
  using namespace WordPetArt;
  const int floor = grassY + 2;
  if (decoMask & 1) {
    const int x = 6, y = floor - 28;
    d.fillRect(x, y + 1, 20, 26, WoodDark);
    d.fillRect(x + 1, y + 2, 18, 1, Wheat);
    d.fillRect(x + 2, y + 4, 16, 22, Ink);
    d.fillRect(x + 2, y + 14, 16, 2, Wood);
    d.fillRect(x + 2, y + 24, 16, 2, Wood);
    d.fillRect(x + 1, y + 27, 3, 1, WoodDark);
    d.fillRect(x + 16, y + 27, 3, 1, WoodDark);
    constexpr uint16_t colors[] = {Col::PINK, Col::CYAN, Col::GOLD, Col::GREEN};
    for (int i = 0; i < 4; ++i) {
      const int bookX = x + 3 + i * 4;
      const int height = 6 + (i % 2);
      d.fillRect(bookX, y + 14 - height, 3, height, colors[i]);
      d.hline(bookX, y + 12, 3, Col::CREAM);
      d.fillRect(bookX, y + 24 - height, 3, height, colors[3 - i]);
      d.pixel(bookX + 1, y + 22, Col::CREAM);
    }
  }
  if (decoMask & 2) {
    const int x = 130, y = floor - 34;
    d.fillRect(x + 12, y + 6, 4, 24, Wood);
    d.fillRect(x + 5, y + 19, 4, 11, Wood);
    for (int dy = 8; dy < 30; dy += 3) d.hline(x + 12, y + dy, 4, Wheat);
    d.fillRoundRect(x + 5, y + 2, 21, 6, WoodDark);
    d.fillRoundRect(x + 6, y, 19, 5, Col::PINK);
    d.fillRoundRect(x, y + 15, 17, 6, WoodDark);
    d.fillRoundRect(x + 1, y + 14, 15, 3, Wheat);
    d.vline(x + 22, y + 7, 7, WoodDark);
    d.fillRect(x + 21, y + 13, 3, 3, Col::GOLD);
    d.fillRoundRect(x + 1, y + 29, 25, 5, WoodDark);
    d.hline(x + 3, y + 30, 21, Wheat);
  }
  if (decoMask & 4) {
    const int x = 28, y = floor - 23;
    if (isNight) {
      const int radius = 10 + (nowMs / 500 % 2);
      d.fillCircle(x + 12, y + 10, radius, rgb565(125, 91, 69));
      d.fillCircle(x + 12, y + 8, 7, rgb565(199, 144, 81));
    }
    d.fillRect(x + 10, y + 7, 2, 13, WoodDark);
    d.fillRect(x + 7, y, 8, 2, WoodDark);
    d.fillRect(x + 5, y + 2, 12, 3, Wheat);
    d.fillRect(x + 3, y + 5, 16, 3, Col::GOLD);
    d.hline(x + 4, y + 8, 14, isNight ? Col::CREAM : WoodDark);
    d.fillRoundRect(x + 4, y + 19, 15, 4, WoodDark);
    d.hline(x + 6, y + 20, 11, Wheat);
  }
  if (decoMask & 8) {
    const int x = 110, y = floor - 17;
    constexpr uint16_t glass = rgb565(77, 156, 175);
    constexpr uint16_t water = rgb565(163, 229, 227);
    d.fillRoundRect(x, y + 1, 18, 15, glass);
    d.fillRoundRect(x + 1, y + 3, 16, 11, water);
    d.hline(x + 2, y + 1, 14, Col::CREAM);
    d.hline(x + 2, y + 5, 14, Col::CYAN);
    d.hline(x + 4, y + 14, 10, Wheat);
    d.hline(x + 3, y + 16, 12, glass);
    const int phase = nowMs / 180 % 16;
    const bool right = phase < 8;
    const int fishX = x + 3 + (right ? phase : 15 - phase);
    d.fillRect(fishX, y + 9, 4, 3, Col::ORANGE);
    d.pixel(fishX + (right ? 3 : 0), y + 9, Ink);
    d.vline(fishX + (right ? -1 : 4), y + 9, 3, Col::GOLD);
    d.pixel(x + 13, y + 7 - nowMs / 320 % 2, Col::WHITE);
  }
}

inline void drawCardboardBoxPet(DisplayST7735& d, int cx, int baseY, uint32_t nowMs) {
  using namespace WordPetArt;
  const int x = cx - 16, y = baseY - 22;
  d.fillRoundRect(x + 1, baseY - 2, 30, 4, rgb565(39, 62, 45));
  d.fillRect(x + 3, y + 9, 26, 12, WoodDark);
  d.fillRect(x + 4, y + 10, 24, 10, Ink);
  static const char* const kitty[] = {
    ".KK........KK.", "KPWK......KWPK", "KWWKKKKKKKKWWK",
    "KWWWWWWWWWWWWK", "KWWWOOWOOWWWWK", "KWWWWWWWWWWWWK",
    "KWPWWWWWWWWPWK", ".KWWWWPPWWWWK.", "..KKKKKKKKKK.."
  };
  const int catY = y + (nowMs / 600 % 2);
  drawPixelArt(d, x + 9, catY, kitty, 14, 9, 1, 1);
  const bool blink = nowMs / 200 % 16 == 0;
  for (int eyeX : {x + 12, x + 18}) {
    d.fillRect(eyeX, catY + 5, 2, blink ? 1 : 2, Ink);
    if (!blink) d.pixel(eyeX, catY + 5, Col::WHITE);
  }
  d.fillRect(x + 3, y + 13, 26, 9, WoodDark);
  d.fillRect(x + 4, y + 14, 24, 7, Wheat);
  d.fillRect(x + 22, y + 14, 6, 7, Wood);
  d.fillRect(x, y + 11, 12, 3, Wood);
  d.fillRect(x + 20, y + 11, 12, 3, Wood);
  d.hline(x + 1, y + 11, 10, Wheat);
  d.hline(x + 21, y + 11, 10, Wheat);
  d.fillRect(x + 11, y + 16, 8, 4, Col::CREAM);
  d.hline(x + 13, y + 17, 4, Wood);
  if (nowMs / 650 % 3 != 2) {
    d.fillRoundRect(x + 23, y - 5, 8, 6, Col::CREAM);
    d.pixel(x + 24, y + 1, Col::CREAM);
    d.hline(x + 25, y - 2, 3, Col::PINK);
  }
}

inline void drawBossMonster(DisplayST7735& d, int cx, int cy, uint8_t hp, uint8_t maxHp,
                            bool charging, int chargePct, bool hurtFlash, bool dodged,
                            uint32_t nowMs) {
  using namespace WordPetArt;
  // Mirror the left half to make a 36 x 28 sprite with a continuous silhouette.
  static const char half[14][10] = {
    ".K...K...", ".YK.KYK..", ".KYYKYYK.",
    "..KKYKKKK", "...KYYYYY", "....KMMMM",
    "...KMPMMM", "..KMMEEEM", ".KMMMPEEM",
    "KMMSSMMMM", "KMSSSKWKK", ".KMSSKSSS",
    "..KKSSSSS", ".....KKKK"
  };
  const int phase = nowMs / 130 % 6;
  const int x = cx - 18 + (hurtFlash ? 2 : 0), y = cy - 14 + abs(phase - 3) - 2;
  if (charging) {
    const int pulse = nowMs / 95 % 3;
    const int reach = 19 + pulse + constrain(chargePct, 0, 100) / 25;
    const uint16_t aura = pulse == 1 ? Col::RED : Col::DARK_RED;
    d.fillCircle(cx, y + 14, reach, aura);
    d.fillCircle(cx, y + 14, reach - 2, rgb565(68, 31, 48));
    sparkle(d, cx - reach + 1, y + 9, Col::RED);
    sparkle(d, cx + reach - 3, y + 18, Col::ORANGE);
  }
  for (int row = 0; row < 14; ++row) {
    for (int col = 0; col < 9; ++col) {
      const char ch = half[row][col];
      if (ch == '.') continue;
      uint16_t color = Ink;
      switch (ch) {
        case 'Y': color = row < 4 ? Col::GOLD : Col::YELLOW; break;
        case 'M': color = rgb565(95, 61, 122); break;
        case 'S': color = rgb565(60, 41, 81); break;
        case 'P': color = Col::PURPLE; break;
        case 'E': color = charging || phase < 3 ? Col::RED : Col::PINK; break;
        case 'W': color = Col::CREAM; break;
      }
      if (hurtFlash && ch != 'K') color = Col::WHITE;
      d.fillRect(x + col * 2, y + row * 2, 2, 2, color);
      d.fillRect(x + (17 - col) * 2, y + row * 2, 2, 2, color);
    }
  }
  if (dodged) {
    const int shieldX = cx + 21, shieldY = y + 10;
    d.fillRect(shieldX, shieldY, 7, 6, Col::CYAN);
    d.hline(shieldX + 1, shieldY + 6, 5, Col::CYAN);
    d.hline(shieldX + 2, shieldY + 7, 3, Col::CYAN);
    sparkle(d, shieldX + 3, shieldY + 3, Col::WHITE);
    sparkle(d, shieldX + 10, shieldY - 1 + phase / 2, Col::CYAN);
  }
  if (maxHp > 0) {
    d.fillRect(cx - 14, cy + 18, 28, 3, Ink);
    d.hline(cx - 13, cy + 19, 26 * min(hp, maxHp) / maxHp, Col::RED);
  }
}

inline void drawFestivalBanner(DisplayST7735& d, uint8_t festId, int topY, uint32_t nowMs) {
  if (!festId) return;
  constexpr uint16_t festive[] = {Col::RED, Col::PINK, Col::GREEN, Col::GOLD};
  const uint16_t color = festive[(festId - 1) % 4];
  for (int x = 13; x < SCREEN_W; x += 32) {
    const int bob = (nowMs / 480 + x / 32) % 2;
    const int y = topY + 2 + bob;
    d.vline(x, topY, 3 + bob, Col::GOLD);
    d.fillRoundRect(x - 4, y + 2, 9, 6, color);
    d.vline(x, y + 2, 6, Col::ORANGE);
    d.pixel(x, y + 8, Col::GOLD);
    const int confetti = topY + 3 + (nowMs / 230 + x / 32 * 2) % 7;
    WordPetArt::sparkle(d, x + 15, confetti, (x / 32 % 2) ? color : Col::YELLOW);
  }
}

inline void drawFriendKitty(DisplayST7735& d, int cx, int baseY, uint8_t stage,
                            uint8_t branch, uint32_t nowMs) {
  const int x = constrain(cx < SCREEN_W - 48 ? cx + 30 : cx - 30, 12, SCREEN_W - 13);
  drawPetWithBranch(d, x, baseY + 6, stage, branch, ANIM_HAPPY, nowMs + 120, 1);
  const int wave = nowMs / 145 % 4;
  drawPixelArt(d, x + 8 + wave / 2, baseY - 23 - wave, ICON_HEART, 8, 7, 1, stage);
  d.pixel(x + 7, baseY - 17 - wave, Col::PINK);
}
