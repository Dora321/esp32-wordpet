#pragma once
#include "display_st7735.h"
#include "sprites.h"

class JuiceEngine {
public:
  void triggerHit(int slotX, int slotY, int gainTextVal, uint8_t combo,
                  bool feverMode, uint32_t nowMs) {
    hitstopUntil = nowMs + HitstopMs;
    kittyCatchUntil = nowMs + CatchMs;
    hitActive = catchActive = true;
    uint16_t color = feverMode ? Col::CYAN : combo >= 3 ? Col::GOLD : Col::CREAM;
    hits[nextHit] = {slotX, slotY, gainTextVal, nowMs, color, true};
    nextHit = (nextHit + 1) % HitSlots;
  }

  void triggerMiss(uint32_t nowMs) {
    missSince = nowMs;
    missActive = true;
  }

  void triggerWobble(uint32_t nowMs) {
    wobbleSince = nowMs;
    wobbleActive = true;
  }

  void triggerSlash(uint32_t nowMs) { slash = {nowMs, true}; }

  void triggerShatter(int cx, int cy, uint16_t color, uint32_t nowMs) {
    shatter = {nowMs, true};
    shatterX = cx;
    shatterY = cy;
    shatterColor = color;
  }

  void triggerStarRain(uint32_t nowMs) { stars = {nowMs, true}; }

  void drawStarRain(DisplayST7735& d, uint32_t nowMs) const {
    const uint32_t age = nowMs - stars.startedAt;
    if (!stars.active || age >= StarMs) return;
    for (int i = 0; i < 22; ++i) {
      const int x = 3 + (i * 71) % (SCREEN_W - 6);
      const int y = (i * 53 + age / (4 + i % 3)) % SCREEN_H;
      const uint16_t color = i % 3 ? Col::GOLD : Col::CREAM;
      d.hline(x - 1, y, 3, color);
      d.vline(x, y - 1, 3, color);
    }
  }

  void update(uint32_t nowMs, DisplayST7735& disp) {
    if (!isHitstop(nowMs)) hitActive = false;
    if (catchActive && !beforeDeadline(nowMs, kittyCatchUntil)) catchActive = false;
    for (Hit& hit : hits) {
      if (hit.active && nowMs - hit.startedAt >= PopupMs) hit.active = false;
    }

    uint32_t missAge = nowMs - missSince;
    uint32_t wobbleAge = nowMs - wobbleSince;
    if (missAge >= 120) missActive = false;
    if (wobbleAge >= 100) wobbleActive = false;
    if (nowMs - slash.startedAt >= SlashMs) slash.active = false;
    if (nowMs - shatter.startedAt >= ShatterMs) shatter.active = false;
    if (nowMs - stars.startedAt >= StarMs) stars.active = false;

    int shakeX = 0;
    if (missActive) shakeX = ((missAge / 20) & 1) ? -2 : 2;
    else if (wobbleActive) shakeX = ((wobbleAge / 20) & 1) ? -1 : 1;
    disp.setOffset(shakeX, 0);
  }

  bool isHitstop(uint32_t nowMs) const {
    return hitActive && beforeDeadline(nowMs, hitstopUntil);
  }

  void drawCrossCard(DisplayST7735& d, uint8_t slot, int x, int y, int w, int h,
                     uint16_t bg, uint16_t border, bool flashWhite) {
    if (w <= 0 || h <= 0) return;
    if (flashWhite) bg = Col::WHITE;
    if (w < 8 || h < 8 || slot > 3) {
      d.fillRoundRect(x, y, w, h, bg);
      d.roundRect(x, y, w, h, border);
      return;
    }

    // Leave the notch transparent so it also works over the moving Fever stripes.
    for (int row = 0; row < h; ++row) {
      bool rim = row == 0 || row == h - 1;
      int left = rim ? 1 : 0;
      int right = w - 1 - left;
      int spanInset = 3 - abs(row - h / 2);
      if (spanInset > 0 && slot == 1) left = spanInset;
      if (spanInset > 0 && slot == 3) right -= spanInset;
      int depth = slot == 0 ? h - 1 - row : row;
      int cy = y + row;
      if ((slot == 0 || slot == 2) && depth < 3) {
        int gap = 2 - depth;
        drawCardSpan(d, x + left, x + w / 2 - gap - 1, cy, bg, border, rim);
        drawCardSpan(d, x + w / 2 + gap + 1, x + right, cy, bg, border, rim);
      } else {
        drawCardSpan(d, x + left, x + right, cy, bg, border, rim);
        if ((slot == 0 || slot == 2) && depth == 3) d.pixel(x + w / 2, cy, border);
      }
    }
  }

  void drawQuizBottomBar(DisplayST7735& d, uint8_t petStage, uint32_t nowMs,
                         bool feverActive, int feverPct, const char* statusMsg,
                         uint16_t statusCol) {
    d.fillRect(0, BarTop, SCREEN_W, SCREEN_H - BarTop, Col::PANEL_BG);
    d.hline(0, BarTop, SCREEN_W, Col::PANEL_CARD);

    int jump = 0;
    if (catchActive && beforeDeadline(nowMs, kittyCatchUntil)) {
      uint32_t age = nowMs - (kittyCatchUntil - CatchMs);
      if (age >= 360) jump = max(1, 4 - abs(static_cast<int>(age) - FishMs) / 36);
    }
    drawBarPet(d, petStage, jump);
    if (statusMsg) d.drawText(37, BarTop, statusMsg, statusCol);

    int fill = constrain(feverPct, 0, 100) * SCREEN_W / 100;
    d.fillRect(0, MeterTop, SCREEN_W, 2, Col::PANEL_CARD);
    d.fillRect(0, MeterTop, fill, 2, feverActive ? Col::CYAN : Col::GOLD);
  }

  void drawQuizFx(DisplayST7735& d, uint32_t nowMs) {
    // Draw oldest first so a new reward remains readable if two overlap.
    for (uint8_t i = 0; i < HitSlots; ++i) {
      const Hit& hit = hits[(nextHit + i) % HitSlots];
      uint32_t age = nowMs - hit.startedAt;
      if (!hit.active || age >= PopupMs) continue;
      if (age < FishMs) {
        int t = static_cast<int>(age);
        int x = hit.x + (24 - hit.x) * t / FishMs;
        int arc = 4 * 24 * t * (FishMs - t) / (FishMs * FishMs);
        int y = hit.y + (118 - hit.y) * t / FishMs - arc;
        drawPixelArt(d, x - 5, y - 3, ICON_FISH, 10, 7, 1, 0);
      }

      char text[16];
      snprintf(text, sizeof(text), "%+d", hit.gain);
      int width = static_cast<int>(strlen(text)) * 6 - 1;
      int x = constrain(hit.x - width / 2, 0, SCREEN_W - width);
      int y = max(0, hit.y - 10 - static_cast<int>(age * 20 / PopupMs));
      d.drawAsciiStr(x + 1, y + 1, text, Col::DARK_TEXT);
      d.drawAsciiStr(x, y, text, hit.color);
    }
    if (shatter.active) {
      constexpr int BurstMs = 72;
      constexpr int8_t dx[] = {-14, -9, 0, 9, 13, 10, 0, -11};
      constexpr int8_t dy[] = {-1, -9, -11, -7, 0, 8, 12, 7};
      const int age = nowMs - shatter.startedAt;
      for (int i = 0; i < 8; ++i) {
        const int burst = min(age, BurstMs);
        const int flight = max(0, age - BurstMs);
        const int span = ShatterMs - BurstMs;
        const int bx = shatterX + dx[i] * burst / BurstMs;
        const int by = shatterY + dy[i] * burst / BurstMs;
        const int x = bx + (23 - bx) * flight * flight / (span * span);
        const int y = by + (119 - by) * flight / span;
        d.fillRect(x, y, 2, 2, i % 3 ? shatterColor : Col::CREAM);
      }
    }
    if (slash.active) {
      const int age = nowMs - slash.startedAt;
      const int frame = age * 3 / SlashMs;
      for (int i = 0; i < 3 - frame; ++i)
        d.drawLine(131 + frame, 34 + i, 156 - frame, 13 + i, Col::WHITE);
      const int y = 28 - age / 9;
      d.drawAsciiStr(101, y + 1, "FAST!", Col::DARK_TEXT);
      d.drawAsciiStr(100, y, "FAST!", Col::GOLD);
    }
    drawStarRain(d, nowMs);
  }

  void drawFeverBackdrop(DisplayST7735& d, int y0, int h, uint32_t nowMs) {
    constexpr int StripePitch = 18;
    constexpr int StripeWidth = 5;
    const int scroll = (nowMs / 45) % StripePitch;
    d.fillRect(0, y0, SCREEN_W, h, rgb565(26, 35, 52));
    for (int row = 0; row < h; ++row) {
      int shift = (scroll + row / 2) % StripePitch;
      for (int x = shift - StripePitch; x < SCREEN_W; x += StripePitch) {
        d.hline(x, y0 + row, StripeWidth, rgb565(33, 48, 65));
      }
    }
  }

  bool screensaverFrameDue(uint32_t nowMs) const {
    return !saverDrawn || nowMs - saverLastFrame >= 200;
  }

  void drawScreensaver(DisplayST7735& d, uint8_t petStage, uint32_t nowMs,
                       const char* clock, const char* stageName, const char* word,
                       const char* pos, const char* ipa, const char* meaning) {
    saverLastFrame = nowMs;
    saverDrawn = true;

    int oldX = d.offsetX, oldY = d.offsetY;
    d.setOffset(0, 0);
    d.clear(rgb565(13, 19, 32));
    d.fillRect(0, 0, SCREEN_W, 47, rgb565(21, 32, 51));
    constexpr uint16_t StarColors[] = {
      rgb565(17, 24, 38), rgb565(28, 38, 56), rgb565(42, 52, 71)
    };
    uint32_t seed = 0xA3421D93u;
    for (int i = 0; i < 23; ++i) {
      seed = seed * 1664525u + 1013904223u;
      int x = 5 + (seed >> 16) % (SCREEN_W - 10);
      int y = 3 + (seed & 0xFFFFu) % 42;
      int phase = (nowMs / 200 + (seed >> 24)) % 12;
      d.pixel(x, y, StarColors[phase == 0 ? 2 : phase < 4 ? 1 : 0]);
    }
    drawPet(d, 29, 40, petStage, ANIM_SLEEP, nowMs, 2);
    if (stageName) {
      d.drawAsciiFitCentered(61, 4, 93, 21, clock, Col::CREAM, 2);
      d.drawText(61 + (93 - d.measureUtf8(stageName)) / 2, 28, stageName, Col::WARM_GRAY);
    } else {
      d.drawAsciiFitCentered(61, 5, 93, 36, clock, Col::CREAM, 3);
    }

    const uint16_t paper = rgb565(230, 222, 201);
    const uint16_t ink = rgb565(48, 44, 39);
    const uint16_t accent = rgb565(83, 99, 91);
    d.fillRoundRect(4, 50, 152, 75, paper);
    d.drawAsciiFitCentered(9, 52, 142, 17, word, ink, 2);
    if (ipa && *ipa) {
      d.drawAsciiFitCentered(9, 72, 43, 9, pos, accent, 1);
      d.drawIpaCentered(54, 73, 94, ipa, rgb565(21, 104, 120));
    } else {
      d.drawAsciiFitCentered(9, 74, 142, 9, pos, accent, 1);
    }
    d.hline(16, 84, 128, rgb565(191, 183, 167));
    if (meaning) d.drawTextWrapped2Lines(10, 85, 140, 26, meaning, ink);
    d.drawTextCentered(112, "A翻义  左右换词  B回主页", accent);
    d.setOffset(oldX, oldY);
  }

private:
  static constexpr uint32_t HitstopMs = 60, CatchMs = 600, PopupMs = 700;
  static constexpr int FishMs = 420;
  static constexpr int BarTop = 113, MeterTop = 126;
  static constexpr uint8_t HitSlots = 4;
  static constexpr uint32_t SlashMs = 140, ShatterMs = 240, StarMs = 620;

  struct TimedEffect {
    uint32_t startedAt = 0;
    bool active = false;
  };

  TimedEffect slash, shatter, stars;
  int shatterX = 0, shatterY = 0;
  uint16_t shatterColor = 0;

  struct Hit {
    int x, y, gain;
    uint32_t startedAt;
    uint16_t color;
    bool active;
  };

  Hit hits[HitSlots]{};
  uint8_t nextHit = 0;
  uint32_t hitstopUntil = 0, kittyCatchUntil = 0;
  uint32_t missSince = 0, wobbleSince = 0, saverLastFrame = 0;
  bool hitActive = false, catchActive = false;
  bool missActive = false, wobbleActive = false, saverDrawn = false;

  static bool beforeDeadline(uint32_t nowMs, uint32_t deadline) {
    return static_cast<int32_t>(deadline - nowMs) > 0;
  }

  static void drawCardSpan(DisplayST7735& d, int from, int to, int y,
                           uint16_t bg, uint16_t border, bool rim) {
    if (from > to) return;
    d.hline(from, y, to - from + 1, rim ? border : bg);
    if (!rim) {
      d.pixel(from, y, border);
      d.pixel(to, y, border);
    }
  }

  static void drawBarSprite(DisplayST7735& d, int x, int y, const char* const* rows,
                            int size, uint8_t stage, bool pet = false) {
    int start = max(0, BarTop - y);
    int end = min(size, MeterTop - y);
    if (start >= end) return;
    drawPixelArt(d, x, y + start, rows + start, size, end - start, 1, stage, pet);
  }

  static void drawBarPet(DisplayST7735& d, uint8_t encoded, int jump) {
    const uint8_t stage = petStageOf(encoded);
    const int x = 14;
    const int baseY = 125;
    const int y = baseY - 10 - jump;
    if (stage == 0) {
      drawBarSprite(d, x + 1, y, SPR_EGG, 16, stage);
      if (jump) {
        d.hline(x + 5, y + 6, 2, Col::PINK);
        d.hline(x + 11, y + 6, 2, Col::PINK);
      }
      return;
    }

    drawBarSprite(d, x, y, SPR_CAT_BASE, 18, encoded, true);
    if (stage == 2) drawBarSprite(d, x, y, SPR_SCHOLAR_ACC, 18, stage);
    if (stage >= 3) drawBarSprite(d, x, y - 2, SPR_WIZARD_ACC, 18, stage);

    uint16_t ink = petPalette(encoded).eye;
    if (jump) {
      for (int eyeX : {x + 5, x + 11}) {
        d.pixel(eyeX, y + 7, ink);
        d.pixel(eyeX + 1, y + 6, ink);
        d.pixel(eyeX + 2, y + 7, ink);
      }
      d.fillRect(x + 8, y + 8, 2, 2, Col::PINK);
    } else {
      d.fillRect(x + 5, y + 6, 2, 2, ink);
      d.fillRect(x + 11, y + 6, 2, 2, ink);
      d.hline(x + 8, y + 8, 2, Col::PINK);
    }
  }
};
