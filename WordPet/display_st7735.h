#pragma once
#include <Arduino.h>
#include <SPI.h>
#include "cn_font12.h"
#include "ipa_font5x7.h"
#include "row_bands.h"

// Xueersi XiaoMiao ESP32 TFT (ST7735 160x128 landscape) pins
constexpr int PIN_TFT_SCK  = 18;
constexpr int PIN_TFT_MOSI = 23;
constexpr int PIN_TFT_RES  = 19; // Shared with SD_MISO on board; keep SD_CS HIGH!
constexpr int PIN_TFT_CS   = 5;
constexpr int PIN_TFT_DC   = 4;
constexpr int PIN_SD_CS    = 22; // Deselect inserted TF card so it never drives GPIO 19

// RGB888 -> RGB565 helper (native endian; framebuffer stores big-endian for fast SPI flush)
constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3);
}

// Color palette (cozy pastel / retro handheld aesthetic)
namespace Col {
  constexpr uint16_t BLACK      = 0x0000;
  constexpr uint16_t WHITE      = 0xFFFF;
  constexpr uint16_t SKY_DAY    = rgb565(130, 205, 255);
  constexpr uint16_t SKY_DAY2   = rgb565(175, 228, 255);
  constexpr uint16_t SKY_NIGHT  = rgb565(20,  28,  66);
  constexpr uint16_t SKY_NIGHT2 = rgb565(34,  44,  96);
  constexpr uint16_t GRASS_DAY  = rgb565(112, 200, 108);
  constexpr uint16_t GRASS_DARK = rgb565(82,  166, 84);
  constexpr uint16_t GRASS_NITE = rgb565(38,  86,  72);
  constexpr uint16_t GRASS_NDK  = rgb565(26,  64,  56);
  constexpr uint16_t PANEL_BG   = rgb565(24,  30,  48);
  constexpr uint16_t PANEL_CARD = rgb565(36,  44,  68);
  constexpr uint16_t PANEL_SEL  = rgb565(64,  92,  156);
  constexpr uint16_t BORDER     = rgb565(96,  118, 168);
  constexpr uint16_t CREAM      = rgb565(255, 248, 228);
  constexpr uint16_t WARM_GRAY  = rgb565(168, 178, 200);
  constexpr uint16_t DARK_TEXT  = rgb565(36,  34,  52);
  constexpr uint16_t YELLOW     = rgb565(255, 214, 72);
  constexpr uint16_t GOLD       = rgb565(255, 184, 48);
  constexpr uint16_t ORANGE     = rgb565(255, 146, 68);
  constexpr uint16_t PINK       = rgb565(255, 122, 162);
  constexpr uint16_t RED        = rgb565(240, 78,  88);
  constexpr uint16_t GREEN      = rgb565(76,  214, 124);
  constexpr uint16_t CYAN       = rgb565(92,  220, 245);
  constexpr uint16_t PURPLE     = rgb565(174, 126, 255);
  constexpr uint16_t DARK_GREEN = rgb565(26,  116, 66);
  constexpr uint16_t DARK_RED   = rgb565(132, 32,  42);
}

// Compact 5x7 ASCII font (0x20..0x7E)
static const uint8_t FONT5X7[95][5] PROGMEM = {
  {0x00,0x00,0x00,0x00,0x00}, // ' '
  {0x00,0x00,0x5F,0x00,0x00}, // '!'
  {0x00,0x07,0x00,0x07,0x00}, // '"'
  {0x14,0x7F,0x14,0x7F,0x14}, // '#'
  {0x24,0x2A,0x7F,0x2A,0x12}, // '$'
  {0x23,0x13,0x08,0x64,0x62}, // '%'
  {0x36,0x49,0x55,0x22,0x50}, // '&'
  {0x00,0x05,0x03,0x00,0x00}, // '''
  {0x00,0x1C,0x22,0x41,0x00}, // '('
  {0x00,0x41,0x22,0x1C,0x00}, // ')'
  {0x14,0x08,0x3E,0x08,0x14}, // '*'
  {0x08,0x08,0x3E,0x08,0x08}, // '+'
  {0x00,0x50,0x30,0x00,0x00}, // ','
  {0x08,0x08,0x08,0x08,0x08}, // '-'
  {0x00,0x60,0x60,0x00,0x00}, // '.'
  {0x20,0x10,0x08,0x04,0x02}, // '/'
  {0x3E,0x51,0x49,0x45,0x3E}, // '0'
  {0x00,0x42,0x7F,0x40,0x00}, // '1'
  {0x42,0x61,0x51,0x49,0x46}, // '2'
  {0x21,0x41,0x45,0x4B,0x31}, // '3'
  {0x18,0x14,0x12,0x7F,0x10}, // '4'
  {0x27,0x45,0x45,0x45,0x39}, // '5'
  {0x3C,0x4A,0x49,0x49,0x30}, // '6'
  {0x01,0x71,0x09,0x05,0x03}, // '7'
  {0x36,0x49,0x49,0x49,0x36}, // '8'
  {0x06,0x49,0x49,0x29,0x1E}, // '9'
  {0x00,0x36,0x36,0x00,0x00}, // ':'
  {0x00,0x56,0x36,0x00,0x00}, // ';'
  {0x08,0x14,0x22,0x41,0x00}, // '<'
  {0x14,0x14,0x14,0x14,0x14}, // '='
  {0x00,0x41,0x22,0x14,0x08}, // '>'
  {0x02,0x01,0x51,0x09,0x06}, // '?'
  {0x32,0x49,0x79,0x41,0x3E}, // '@'
  {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
  {0x7F,0x49,0x49,0x49,0x36}, // 'B'
  {0x3E,0x41,0x41,0x41,0x22}, // 'C'
  {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
  {0x7F,0x49,0x49,0x49,0x41}, // 'E'
  {0x7F,0x09,0x09,0x09,0x01}, // 'F'
  {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
  {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
  {0x00,0x41,0x7F,0x41,0x00}, // 'I'
  {0x20,0x40,0x41,0x3F,0x01}, // 'J'
  {0x7F,0x08,0x14,0x22,0x41}, // 'K'
  {0x7F,0x40,0x40,0x40,0x40}, // 'L'
  {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
  {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
  {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
  {0x7F,0x09,0x09,0x09,0x06}, // 'P'
  {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
  {0x7F,0x09,0x19,0x29,0x46}, // 'R'
  {0x46,0x49,0x49,0x49,0x31}, // 'S'
  {0x01,0x01,0x7F,0x01,0x01}, // 'T'
  {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
  {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
  {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
  {0x63,0x14,0x08,0x14,0x63}, // 'X'
  {0x07,0x08,0x70,0x08,0x07}, // 'Y'
  {0x61,0x51,0x49,0x45,0x43}, // 'Z'
  {0x00,0x7F,0x41,0x41,0x00}, // '['
  {0x02,0x04,0x08,0x10,0x20}, // '\'
  {0x00,0x41,0x41,0x7F,0x00}, // ']'
  {0x04,0x02,0x01,0x02,0x04}, // '^'
  {0x40,0x40,0x40,0x40,0x40}, // '_'
  {0x00,0x01,0x02,0x04,0x00}, // '`'
  {0x20,0x54,0x54,0x54,0x78}, // 'a'
  {0x7F,0x48,0x44,0x44,0x38}, // 'b'
  {0x38,0x44,0x44,0x44,0x20}, // 'c'
  {0x38,0x44,0x44,0x48,0x7F}, // 'd'
  {0x38,0x54,0x54,0x54,0x18}, // 'e'
  {0x08,0x7E,0x09,0x01,0x02}, // 'f'
  {0x0C,0x52,0x52,0x52,0x3E}, // 'g'
  {0x7F,0x08,0x04,0x04,0x78}, // 'h'
  {0x00,0x44,0x7D,0x40,0x00}, // 'i'
  {0x20,0x40,0x44,0x3D,0x00}, // 'j'
  {0x7F,0x10,0x28,0x44,0x00}, // 'k'
  {0x00,0x41,0x7F,0x40,0x00}, // 'l'
  {0x7C,0x04,0x18,0x04,0x78}, // 'm'
  {0x7C,0x08,0x04,0x04,0x78}, // 'n'
  {0x38,0x44,0x44,0x44,0x38}, // 'o'
  {0x7C,0x14,0x14,0x14,0x08}, // 'p'
  {0x08,0x14,0x14,0x18,0x7C}, // 'q'
  {0x7C,0x08,0x04,0x04,0x08}, // 'r'
  {0x48,0x54,0x54,0x54,0x20}, // 's'
  {0x04,0x3F,0x44,0x40,0x20}, // 't'
  {0x3C,0x40,0x40,0x20,0x7C}, // 'u'
  {0x1C,0x20,0x40,0x20,0x1C}, // 'v'
  {0x3C,0x40,0x30,0x40,0x3C}, // 'w'
  {0x44,0x28,0x10,0x28,0x44}, // 'x'
  {0x0C,0x50,0x50,0x50,0x3C}, // 'y'
  {0x44,0x64,0x54,0x4C,0x44}, // 'z'
  {0x00,0x08,0x36,0x41,0x00}, // '{'
  {0x00,0x00,0x7F,0x00,0x00}, // '|'
  {0x00,0x41,0x36,0x08,0x00}, // '}'
  {0x10,0x08,0x08,0x10,0x08}, // '~'
};

class DisplayST7735 {
public:
  uint16_t fb[SCREEN_W * SCREEN_H];
  int offsetX = 0, offsetY = 0;

  void setOffset(int ox, int oy) {
    offsetX = ox;
    offsetY = oy;
  }

  void begin() {
    forceFull = true;
    // Keep inserted TF card deselected (Hi-Z on MISO/GPIO 19) before touching TFT_RES
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);

    pinMode(PIN_TFT_CS, OUTPUT);
    pinMode(PIN_TFT_DC, OUTPUT);
    pinMode(PIN_TFT_RES, OUTPUT);
    digitalWrite(PIN_TFT_CS, HIGH);

    spi.begin(PIN_TFT_SCK, -1, PIN_TFT_MOSI, PIN_TFT_CS);

    // Hard reset
    digitalWrite(PIN_TFT_CS, LOW);
    digitalWrite(PIN_TFT_RES, HIGH); delay(50);
    digitalWrite(PIN_TFT_RES, LOW);  delay(50);
    digitalWrite(PIN_TFT_RES, HIGH); delay(150);
    digitalWrite(PIN_TFT_CS, HIGH);

    spi.beginTransaction(tftSpiSettings());
    writeCmd(0x01); delay(150); // SWRESET
    writeCmd(0x11); delay(120); // SLPOUT

    const uint8_t frm1[] = {0x01, 0x2C, 0x2D};
    writeCmdData(0xB1, frm1, 3);
    writeCmdData(0xB2, frm1, 3);
    const uint8_t frm3[] = {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D};
    writeCmdData(0xB3, frm3, 6);

    const uint8_t invctr = 0x07;
    writeCmdData(0xB4, &invctr, 1);

    const uint8_t pw1[] = {0xA2, 0x02, 0x84};
    writeCmdData(0xC0, pw1, 3);
    const uint8_t pw2 = 0xC5;
    writeCmdData(0xC1, &pw2, 1);
    const uint8_t pw3[] = {0x0A, 0x00};
    writeCmdData(0xC2, pw3, 2);
    const uint8_t pw4[] = {0x8A, 0x2A};
    writeCmdData(0xC3, pw4, 2);
    const uint8_t pw5[] = {0x8A, 0xEE};
    writeCmdData(0xC4, pw5, 2);
    const uint8_t vm1 = 0x0E;
    writeCmdData(0xC5, &vm1, 1);

    const uint8_t colmod = 0x05; // 16-bit RGB565
    writeCmdData(0x3A, &colmod, 1);
    delay(20);

    // Verified XiaoMiao rotation=1 (0x60) + rgb=False BGR bit (0x08) = 0x68, invert=False
    const uint8_t madctl = 0x68;
    writeCmdData(0x36, &madctl, 1);
    writeCmd(0x20); // INVOFF
    delay(10);

    const uint8_t gmctrp[] = {0x02,0x1C,0x07,0x12,0x37,0x32,0x29,0x2D,0x29,0x25,0x2B,0x39,0x00,0x01,0x03,0x10};
    const uint8_t gmctrn[] = {0x03,0x1D,0x07,0x06,0x2E,0x2C,0x29,0x2D,0x2E,0x2E,0x37,0x3F,0x00,0x00,0x02,0x10};
    writeCmdData(0xE0, gmctrp, 16);
    writeCmdData(0xE1, gmctrn, 16);

    writeCmd(0x13); // NORON
    delay(10);
    writeCmd(0x29); // DISPON
    spi.endTransaction();
    delay(80);

    clear(Col::BLACK);
    show();
  }

  inline uint16_t swap16(uint16_t c) const {
    return (uint16_t)((c >> 8) | (c << 8));
  }

  void clear(uint16_t color) {
    uint16_t sw = swap16(color);
    for (int i = 0; i < SCREEN_W * SCREEN_H; ++i) fb[i] = sw;
  }

  inline void pixel(int x, int y, uint16_t color) {
    x += offsetX;
    y += offsetY;
    if ((unsigned)x >= SCREEN_W || (unsigned)y >= SCREEN_H) return;
    fb[y * SCREEN_W + x] = swap16(color);
  }

  void drawLine(int x0, int y0, int x1, int y1, uint16_t color) {
    const int dx = abs(x1 - x0), dy = -abs(y1 - y0);
    const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    while (true) {
      pixel(x0, y0, color);
      if (x0 == x1 && y0 == y1) break;
      const int twice = 2 * error;
      if (twice >= dy) { error += dy; x0 += sx; }
      if (twice <= dx) { error += dx; y0 += sy; }
    }
  }

  void hline(int x, int y, int w, uint16_t color) {
    x += offsetX;
    y += offsetY;
    if (y < 0 || y >= SCREEN_H || w <= 0) return;
    int x0 = max(0, x);
    int x1 = min(SCREEN_W, x + w);
    uint16_t sw = swap16(color);
    uint16_t* row = &fb[y * SCREEN_W];
    for (int i = x0; i < x1; ++i) row[i] = sw;
  }

  void vline(int x, int y, int h, uint16_t color) {
    x += offsetX;
    y += offsetY;
    if (x < 0 || x >= SCREEN_W || h <= 0) return;
    int y0 = max(0, y);
    int y1 = min(SCREEN_H, y + h);
    uint16_t sw = swap16(color);
    for (int j = y0; j < y1; ++j) fb[j * SCREEN_W + x] = sw;
  }

  void fillRect(int x, int y, int w, int h, uint16_t color) {
    x += offsetX;
    y += offsetY;
    if (w <= 0 || h <= 0) return;
    int x0 = max(0, x), y0 = max(0, y);
    int x1 = min(SCREEN_W, x + w), y1 = min(SCREEN_H, y + h);
    uint16_t sw = swap16(color);
    for (int j = y0; j < y1; ++j) {
      uint16_t* row = &fb[j * SCREEN_W];
      for (int i = x0; i < x1; ++i) row[i] = sw;
    }
  }

  void rect(int x, int y, int w, int h, uint16_t color) {
    hline(x, y, w, color);
    hline(x, y + h - 1, w, color);
    vline(x, y, h, color);
    vline(x + w - 1, y, h, color);
  }

  void fillRoundRect(int x, int y, int w, int h, uint16_t color) {
    if (w < 4 || h < 4) { fillRect(x, y, w, h, color); return; }
    hline(x + 1, y, w - 2, color);
    fillRect(x, y + 1, w, h - 2, color);
    hline(x + 1, y + h - 1, w - 2, color);
  }

  void roundRect(int x, int y, int w, int h, uint16_t color) {
    if (w < 4 || h < 4) { rect(x, y, w, h, color); return; }
    hline(x + 1, y, w - 2, color);
    hline(x + 1, y + h - 1, w - 2, color);
    vline(x, y + 1, h - 2, color);
    vline(x + w - 1, y + 1, h - 2, color);
  }

  void fillCircle(int cx, int cy, int r, uint16_t color) {
    for (int dy = -r; dy <= r; ++dy) {
      int dx = (int)sqrtf((float)(r * r - dy * dy) + 0.25f);
      hline(cx - dx, cy + dy, dx * 2 + 1, color);
    }
  }

  void drawAsciiChar(int x, int y, char c, uint16_t color, int scale = 1) {
    if (c < 0x20 || c > 0x7E) c = '?';
    drawGlyph(x, y, FONT5X7[c - 0x20], color, scale);
  }

  void drawGlyph(int x, int y, const uint8_t* colData, uint16_t color, int scale) {
    for (int col = 0; col < 5; ++col) {
      uint8_t bits = pgm_read_byte(&colData[col]);
      for (int row = 0; row < 7; ++row) {
        if (bits & (1 << row)) {
          if (scale == 1) pixel(x + col, y + row, color);
          else fillRect(x + col * scale, y + row * scale, scale, scale, color);
        }
      }
    }
  }

  int measureIpaStr(const char* utf8, int scale = 1) const {
    return wp_ipa::measure(utf8, scale);
  }

  void drawIpaGlyph(int x, int y, uint16_t cp, uint16_t color, int scale) {
    const auto* glyph = ipaGlyphFind(cp);
    if (glyph) drawGlyph(x, y, glyph, color, scale);
    else drawAsciiChar(x, y, cp <= 0x7E ? static_cast<char>(cp) : '?', color, scale);
  }

  void drawIpaStr(int x, int y, const char* utf8, uint16_t color, int scale = 1) {
    if (!utf8 || scale <= 0) return;
    while (*utf8) {
      const uint16_t cp = wp_ipa::next(utf8);
      drawIpaGlyph(x, y, cp, color, scale);
      x += wp_ipa::advance(cp) * scale;
    }
  }

  void drawIpaCentered(int x, int y, int w, const char* bareIpa, uint16_t color) {
    wp_ipa::drawCentered(x, w, bareIpa, [this, y, color](int left, uint16_t cp) {
      drawIpaGlyph(left, y, cp, color, 1);
    });
  }

  void drawAsciiStr(int x, int y, const char* s, uint16_t color, int scale = 1) {
    int cx = x;
    while (*s) {
      drawAsciiChar(cx, y, *s++, color, scale);
      cx += 6 * scale;
    }
  }

  void drawAsciiCentered(int y, const char* s, uint16_t color, int scale = 1) {
    int len = strlen(s);
    int w = len * 6 * scale - scale;
    drawAsciiStr((SCREEN_W - w) / 2, y, s, color, scale);
  }

  void drawAsciiFitCentered(int x, int y, int w, int h, const char* s,
                            uint16_t color, int maxScale = 2) {
    if (!s || !*s || w <= 0 || h <= 0) return;
    int widthAtScale1 = static_cast<int>(strlen(s)) * 6 - 1;
    int scale = maxScale > 1 && maxScale <= w / widthAtScale1 ? maxScale : 1;
    drawAsciiStr(x + (w - widthAtScale1 * scale) / 2,
                 y + (h - 7 * scale) / 2, s, color, scale);
  }

  bool findCnGlyph(uint16_t cp, uint16_t outRows[12]) const {
#ifdef WP_CN_FONT_PACKED
    return wpFindCnGlyph12(cp, outRows);
#else
    int lo = 0, hi = CN_FONT_COUNT - 1;
    while (lo <= hi) {
      int mid = (lo + hi) >> 1;
      uint16_t mcp = pgm_read_word(&CN_FONT_12[mid].codepoint);
      if (mcp == cp) {
        for (int r = 0; r < 12; ++r) outRows[r] = pgm_read_word(&CN_FONT_12[mid].rows[r]);
        return true;
      }
      if (mcp < cp) lo = mid + 1;
      else hi = mid - 1;
    }
    return false;
#endif
  }

  int measureUtf8(const char* s) const {
    int w = 0;
    uint16_t cp;
    while (*s) w += nextTextGlyph(s, cp);
    return w;
  }

  // Draws mixed UTF-8 (12x12 Chinese + 5x7 ASCII vertically centered in 12px line)
  void drawText(int x, int y, const char* s, uint16_t color) {
    drawTextRange(x, y, s, nullptr, color);
  }

  void drawTextCentered(int y, const char* s, uint16_t color) {
    int w = measureUtf8(s);
    drawText((SCREEN_W - w) / 2, y, s, color);
  }

  void drawTextWrapped2Lines(int x, int y, int w, int h, const char* utf8,
                             uint16_t color) {
    if (!utf8 || !*utf8 || w <= 0 || h <= 0) return;
    int firstWidth;
    const char* second = fitTextLine(utf8, w, firstWidth);
    if (!*second) {
      drawTextRange(x + (w - firstWidth) / 2, y + (h - 12) / 2, utf8, second, color);
      return;
    }

    int secondWidth;
    const char* end = fitTextLine(second, w, secondWidth);
    int top = y + (h - 26) / 2;
    drawTextRange(x + (w - firstWidth) / 2, top, utf8, second, color);
    drawTextRange(x + (w - secondWidth) / 2, top + 14, second, end, color);
  }

  void drawCnChar(int x, int y, uint16_t cp, uint16_t color) {
    uint16_t rows[12];
    if (!findCnGlyph(cp, rows)) {
      rect(x + 1, y + 1, 10, 10, color);
      return;
    }
    for (int r = 0; r < 12; ++r) {
      uint16_t bits = rows[r];
      for (int c = 0; c < 12; ++c) {
        if (bits & (1 << (11 - c))) pixel(x + c, y + r, color);
      }
    }
  }

  void show(uint32_t now = millis()) {
    RowBands bands = dirtyRows(fb, rowHash);
    if (forceFull || now - lastFullFlushMs >= 2000 || bands.dirty > 96) {
      bands.count = 1;
      bands.ranges[0] = {0, SCREEN_H - 1};
      forceFull = false;
      lastFullFlushMs = now;
    }
    if (!bands.count) return;

    spi.beginTransaction(tftSpiSettings());
    for (uint8_t i = 0; i < bands.count; ++i) {
      const RowBand band = bands.ranges[i];
      const uint8_t caset[] = {0, 0, 0, SCREEN_W - 1};
      const uint8_t raset[] = {0, band.first, 0, band.last};
      writeCmdData(0x2A, caset, sizeof(caset));
      writeCmdData(0x2B, raset, sizeof(raset));
      digitalWrite(PIN_TFT_CS, LOW);
      digitalWrite(PIN_TFT_DC, LOW);
      spi.write(0x2C); // RAMWR
      digitalWrite(PIN_TFT_DC, HIGH);
      spi.writeBytes(reinterpret_cast<const uint8_t*>(fb + band.first * SCREEN_W),
                     (band.last - band.first + 1) * SCREEN_W * sizeof(fb[0]));
      digitalWrite(PIN_TFT_CS, HIGH);
    }
    spi.endTransaction();
  }

private:
  SPIClass spi{HSPI};
  uint64_t rowHash[SCREEN_H]{};
  bool forceFull = true;
  uint32_t lastFullFlushMs = 0;

  static SPISettings tftSpiSettings() {
    return SPISettings(27000000, MSBFIRST, SPI_MODE0);
  }

  static int nextTextGlyph(const char*& s, uint16_t& cp) {
    uint8_t lead = static_cast<uint8_t>(*s++);
    if (lead < 0x80) {
      cp = lead;
      return 6;
    }

    // The bitmap font covers BMP code points. Skip unsupported or malformed bytes.
    int count = (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : 0;
    if (!count) return 0;

    uint16_t value = lead & (count == 1 ? 0x1F : 0x0F);
    for (int i = 0; i < count; ++i) {
      uint8_t tail = static_cast<uint8_t>(s[i]);
      if ((tail & 0xC0) != 0x80) return 0;
      value = (value << 6) | (tail & 0x3F);
    }
    s += count;
    cp = value;
    return 12;
  }

  static const char* fitTextLine(const char* s, int maxWidth, int& width) {
    width = 0;
    while (*s) {
      const char* next = s;
      uint16_t cp;
      int advance = nextTextGlyph(next, cp);
      if (advance > maxWidth - width) break;
      width += advance;
      s = next;
    }
    return s;
  }

  void drawTextRange(int x, int y, const char* s, const char* end, uint16_t color) {
    while (s != end && *s) {
      uint16_t cp;
      int advance = nextTextGlyph(s, cp);
      if (advance == 6) drawAsciiChar(x, y + 3, static_cast<char>(cp), color);
      if (advance == 12) drawCnChar(x, y, cp, color);
      x += advance;
    }
  }

  void writeCmd(uint8_t cmd) {
    digitalWrite(PIN_TFT_CS, LOW);
    digitalWrite(PIN_TFT_DC, LOW);
    spi.write(cmd);
    digitalWrite(PIN_TFT_CS, HIGH);
  }

  void writeCmdData(uint8_t cmd, const uint8_t* data, size_t len) {
    digitalWrite(PIN_TFT_CS, LOW);
    digitalWrite(PIN_TFT_DC, LOW);
    spi.write(cmd);
    if (len > 0) {
      digitalWrite(PIN_TFT_DC, HIGH);
      spi.writeBytes(data, len);
    }
    digitalWrite(PIN_TFT_CS, HIGH);
  }
};
