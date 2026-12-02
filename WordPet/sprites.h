#pragma once
#include "display_st7735.h"
#include "pet_palette.h"

enum PetMoodAnim : uint8_t {
  ANIM_IDLE = 0,
  ANIM_HAPPY,
  ANIM_SAD,
  ANIM_SLEEP,
  ANIM_EAT
};

// Palette map for pixel art strings ('.' = transparent)
inline uint16_t spriteColor(char ch, uint8_t encoded, bool pet = false) {
  const uint8_t stage = petStageOf(encoded);
  if (pet || petSkinOf(encoded)) {
    const auto& palette = petPalette(encoded);
    switch (ch) {
      case 'W': return palette.white;
      case 'C': return palette.cream;
      case 'O': return stage == 3 ? rgb565(184, 134, 255) : palette.orange;
      case 'K': return palette.ink;
    }
  }
  switch (ch) {
    case 'K': return rgb565(42, 34, 54);     // dark outline
    case 'W': return rgb565(255, 250, 238);  // cream/white fur
    case 'C': return (stage == 0) ? rgb565(248, 224, 174)
                   : (stage == 1) ? rgb565(255, 198, 128)
                   : (stage == 2) ? rgb565(255, 184, 102)
                                  : rgb565(246, 232, 255); // body shade
    case 'O': return (stage == 3) ? rgb565(184, 134, 255) : rgb565(242, 146, 72); // stripes / magic
    case 'P': return rgb565(255, 146, 174);  // pink ears / blush / nose
    case 'G': return rgb565(94, 192, 255);   // glasses / cyan accent
    case 'H': return (stage == 2) ? rgb565(48, 72, 138) : rgb565(112, 62, 196); // hat
    case 'Y': return rgb565(255, 218, 76);   // gold star / crown / egg spot
    case 'B': return rgb565(120, 190, 255);  // sweat / tear
    case 'R': return rgb565(242, 84, 96);    // heart / ribbon
    case 'F': return rgb565(118, 186, 232);  // fish blue
    case 'f': return rgb565(214, 238, 255);  // fish belly
    default:  return 0;
  }
}

inline void drawPixelArt(DisplayST7735& d, int x, int y, const char* const* rows, int w, int h, int scale, uint8_t stage, bool pet = false) {
  for (int r = 0; r < h; ++r) {
    const char* line = rows[r];
    for (int c = 0; c < w; ++c) {
      char ch = line[c];
      if (ch == '.' || ch == ' ') continue;
      uint16_t col = spriteColor(ch, stage, pet);
      if (scale == 1) d.pixel(x + c, y + r, col);
      else d.fillRect(x + c * scale, y + r * scale, scale, scale, col);
    }
  }
}

// 8x7 Heart icon
static const char* const ICON_HEART[7] = {
  ".RR..RR.",
  "RRRRRRRR",
  "RRRRRRRR",
  "RRRRRRRR",
  ".RRRRRR.",
  "..RRRR..",
  "...RR..."
};

// 10x7 Fish (小鱼干) icon
static const char* const ICON_FISH[7] = {
  "...FFFF...",
  "F.FFFFFF..",
  "FFFKFFFFF.",
  "FFFffFFFFF",
  "FFfffffff.",
  "F.FFFFFF..",
  "...FFFF..."
};

// 7x7 Star icon
static const char* const ICON_STAR[7] = {
  "...Y...",
  "...Y...",
  ".YYYYY.",
  "..YYY..",
  ".YY.YY.",
  "Y.....Y",
  "......."
};

// Stage 0: Word Egg (16x16)
static const char* const SPR_EGG[16] = {
  "......KKKK......",
  "....KKWWWWKK....",
  "...KWWYWWWWWK...",
  "..KWWYYWWWWWCK..",
  "..KWWWWWWWWCCK..",
  ".KWWWWWWWWWCCCK.",
  ".KWWKWWWWKWWCCK.",
  ".KWPWWWWWWPWCCK.",
  ".KWWWWWWWWWWCCK.",
  ".KWWWWWWYYWWCCK.",
  ".KCWWWWYYYWWCCK.",
  "..KCCWWWWWWCCK..",
  "..KCCCWWWWCCCK..",
  "...KKCCCCCCKK...",
  ".....KKKKKK.....",
  "................"
};

// Stage 1: Cute Kitten (18x18)
static const char* const SPR_CAT_BASE[18] = {
  "..KK..........KK..",
  ".KWWK........KWWK.",
  ".KWPWK.KKKK.KWPWK.",
  ".KWPWKKWWWWKKWPWK.",
  ".KWOWWWWWWWWWWOWK.",
  ".KWWWWWOOOWWWWWWK.",
  "KWWWWWWWWWWWWWWWWK",
  "KWWWWWWWWWWWWWWWWK",
  "KWWPWWWWWWWWWPPWWK",
  "KWWWWWWWWWWWWWWWWK",
  ".KWWWWWWWWWWWWWWK.",
  "..KKWWWWWWWWWWKK..",
  "..KWWCWWWWWWCWWK..",
  ".KWWWCWWWWWWCWWWK.",
  ".KWWWWWWWWWWWWWWK.",
  "..KWWKWWWWWWKWWK..",
  "...KK.KKKKKK.KK...",
  ".................."
};

// Stage 2: Scholar Cat hat/glasses overlay (18x18)
static const char* const SPR_SCHOLAR_ACC[18] = {
  "....HHHHHHHHHH....",
  "..HHHHHHHHHHHHHH..",
  "....HHHHHHHHHH..Y.",
  "................Y.",
  "..................",
  "..................",
  "...GGGG..GGGG.....",
  "..G....GG....G....",
  "...GGGG..GGGG.....",
  "..................",
  ".......RR.........",
  "......RRRR........",
  "..................",
  "..................",
  "..................",
  "..................",
  "..................",
  ".................."
};

// Stage 3: Wizard Cat hat & magic aura (18x18)
static const char* const SPR_WIZARD_ACC[18] = {
  "........HH........",
  ".......HHHH.......",
  "......HHYYHH......",
  ".....HHHHHHHH.....",
  "...HHHHHHHHHHHH...",
  "..YYYYYYYYYYYYYY..",
  "..................",
  "..................",
  "..................",
  "..................",
  "......YYYYYY......",
  ".......RRRR.......",
  "Y................Y",
  "..................",
  "..................",
  "..................",
  "..................",
  ".................."
};

// Draw animated pet centered around (cx, baseY) at given scale (2 = 36x36)
inline void petMotion(uint8_t stage, PetMoodAnim anim, uint32_t nowMs, int& bob, int& tiltX) {
  bob = tiltX = 0;
  if (anim == ANIM_HAPPY) {
    int phase = (nowMs / 90) % 4;
    bob = (phase == 1 || phase == 2) ? -6 : 0;
  } else if (anim == ANIM_EAT) {
    bob = ((nowMs / 120) % 2) ? -2 : 0;
  } else if (anim == ANIM_SLEEP) {
    bob = ((nowMs / 700) % 2) ? 1 : 0;
  } else if (anim == ANIM_SAD) {
    tiltX = ((nowMs / 140) % 2) ? -1 : 1;
  } else {
    bob = ((nowMs / 450) % 2) ? -2 : 0;
    if (stage == 0) tiltX = ((nowMs / 350) % 4 == 1) ? -1 : (((nowMs / 350) % 4 == 3) ? 1 : 0);
  }

}

inline void drawPet(DisplayST7735& d, int cx, int baseY, uint8_t encoded, PetMoodAnim anim,
                    uint32_t nowMs, int scale = 2, bool builtInHat = true) {
  const uint8_t stage = petStageOf(encoded);
  const auto& palette = petPalette(encoded);
  int bob, tiltX;
  petMotion(stage, anim, nowMs, bob, tiltX);
  // Ground shadow
  int shW = (stage == 0 ? 12 : 14) * scale - (bob < -2 ? 4 : 0);
  d.fillRoundRect(cx - shW / 2, baseY - 2, shW, 4, rgb565(30, 62, 42));

  if (stage == 0) {
    int x = cx - (16 * scale) / 2 + tiltX;
    int y = baseY - 16 * scale + bob;
    drawPixelArt(d, x, y, SPR_EGG, 16, 16, scale, stage);
    // Blinking cute egg eyes override
    bool blink = ((nowMs / 250) % 14 == 0);
    if (anim == ANIM_HAPPY) {
      d.fillRect(x + 4 * scale, y + 6 * scale, 2 * scale, scale, Col::PINK);
      d.fillRect(x + 10 * scale, y + 6 * scale, 2 * scale, scale, Col::PINK);
    } else if (blink || anim == ANIM_SLEEP) {
      d.fillRect(x + 4 * scale, y + 6 * scale, 2 * scale, scale, rgb565(255, 250, 238));
      d.fillRect(x + 10 * scale, y + 6 * scale, 2 * scale, scale, rgb565(255, 250, 238));
      d.hline(x + 4 * scale, y + 7 * scale, 2 * scale, rgb565(42, 34, 54));
      d.hline(x + 10 * scale, y + 7 * scale, 2 * scale, rgb565(42, 34, 54));
    }
    return;
  }

  int x = cx - (18 * scale) / 2 + tiltX;
  int y = baseY - 18 * scale + bob;

  // Wagging tail behind body
  int tailSwing = ((nowMs / 280) % 2) ? 0 : 2;
  d.fillRect(x + 16 * scale, y + (11 - tailSwing) * scale, 2 * scale, 4 * scale, spriteColor('O', encoded, true));
  d.fillRect(x + 17 * scale, y + (9 - tailSwing) * scale, 2 * scale, 2 * scale, palette.white);

  // Base kitty body
  drawPixelArt(d, x, y, SPR_CAT_BASE, 18, 18, scale, encoded, true);

  // Expressive eyes & mouth
  uint16_t eyeCol = palette.eye;
  uint16_t mouthCol = rgb565(236, 98, 130);
  bool blink = ((nowMs / 220) % 16 == 0);

  if (anim == ANIM_HAPPY) {
    // ^ ^ happy eyes
    d.fillRect(x + 5 * scale, y + 7 * scale, scale, scale, eyeCol);
    d.fillRect(x + 6 * scale, y + 6 * scale, scale, scale, eyeCol);
    d.fillRect(x + 7 * scale, y + 7 * scale, scale, scale, eyeCol);
    d.fillRect(x + 10 * scale, y + 7 * scale, scale, scale, eyeCol);
    d.fillRect(x + 11 * scale, y + 6 * scale, scale, scale, eyeCol);
    d.fillRect(x + 12 * scale, y + 7 * scale, scale, scale, eyeCol);
    // Open happy mouth
    d.fillRect(x + 8 * scale, y + 9 * scale, 2 * scale, 2 * scale, mouthCol);
  } else if (anim == ANIM_SLEEP) {
    // - - closed eyes
    d.fillRect(x + 5 * scale, y + 7 * scale, 3 * scale, scale, eyeCol);
    d.fillRect(x + 10 * scale, y + 7 * scale, 3 * scale, scale, eyeCol);
    d.fillRect(x + 8 * scale, y + 9 * scale, 2 * scale, scale, mouthCol);
  } else if (anim == ANIM_SAD) {
    // > < eyes + sweat drop
    d.fillRect(x + 5 * scale, y + 7 * scale, 2 * scale, scale, eyeCol);
    d.fillRect(x + 11 * scale, y + 7 * scale, 2 * scale, scale, eyeCol);
    d.fillRect(x + 8 * scale, y + 9 * scale, 2 * scale, scale, eyeCol);
    d.fillRect(x + 15 * scale, y + 4 * scale, scale, 2 * scale, Col::CYAN);
  } else if (anim == ANIM_EAT) {
    // Bright eyes + munching mouth
    d.fillRect(x + 5 * scale, y + 6 * scale, 2 * scale, 2 * scale, eyeCol);
    d.fillRect(x + 11 * scale, y + 6 * scale, 2 * scale, 2 * scale, eyeCol);
    bool open = ((nowMs / 150) % 2) == 0;
    d.fillRect(x + 8 * scale, y + 9 * scale, 2 * scale, open ? 2 * scale : scale, mouthCol);
    // Floating little fish near mouth
    drawPixelArt(d, x + 11 * scale, y + 10 * scale, ICON_FISH, 10, 7, 1, stage);
  } else {
    // Normal idle cute eyes with white sparkle highlight
    if (blink) {
      d.fillRect(x + 5 * scale, y + 6 * scale, 2 * scale, scale, palette.white);
      d.fillRect(x + 11 * scale, y + 6 * scale, 2 * scale, scale, palette.white);
      d.fillRect(x + 5 * scale, y + 7 * scale, 2 * scale, scale, eyeCol);
      d.fillRect(x + 11 * scale, y + 7 * scale, 2 * scale, scale, eyeCol);
    } else {
      d.fillRect(x + 5 * scale, y + 6 * scale, 2 * scale, 2 * scale, eyeCol);
      d.fillRect(x + 11 * scale, y + 6 * scale, 2 * scale, 2 * scale, eyeCol);
      d.pixel(x + 5 * scale, y + 6 * scale, Col::WHITE);
      d.pixel(x + 11 * scale, y + 6 * scale, Col::WHITE);
    }
    // Cute 'w' cat nose/mouth
    d.fillRect(x + 8 * scale, y + 8 * scale, 2 * scale, scale, mouthCol);
    d.pixel(x + 8 * scale - 1, y + 9 * scale, eyeCol);
    d.pixel(x + 10 * scale, y + 9 * scale, eyeCol);
  }

  // Evolution stage accessories (hat / glasses / wizard hat)
  if (stage == 2 && builtInHat) {
    drawPixelArt(d, x, y - 2 * scale, SPR_SCHOLAR_ACC, 18, 18, scale, stage);
  } else if (stage >= 3 && builtInHat) {
    drawPixelArt(d, x, y - 4 * scale, SPR_WIZARD_ACC, 18, 18, scale, stage);
  }

  // Sleeping Zzz animation
  if (anim == ANIM_SLEEP) {
    int zy = ((nowMs / 300) % 6);
    d.drawAsciiStr(x + 15 * scale, y - 2 - zy, "Z", Col::CYAN, 1);
    d.drawAsciiStr(x + 18 * scale, y - 8 - zy, "z", Col::YELLOW, 1);
  }
}
