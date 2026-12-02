#pragma once

#include <stddef.h>
#include <stdint.h>
#ifdef ARDUINO
#include <pgmspace.h>
#endif

struct IpaGlyph {
  uint16_t codepoint;
  uint8_t columns[5];
};

static const IpaGlyph IPA_GLYPHS[]
#ifdef ARDUINO
    PROGMEM
#endif
    = {
  {0x00E6, {0x38,0x44,0x7C,0x54,0x58}}, // æ
  {0x00F0, {0x30,0x48,0x4A,0x49,0x3E}}, // ð
  {0x014B, {0x7C,0x04,0x04,0x44,0x38}}, // ŋ
  {0x0251, {0x38,0x44,0x44,0x3C,0x40}}, // ɑ
  {0x0252, {0x3C,0x40,0x44,0x44,0x38}}, // ɒ
  {0x0254, {0x44,0x44,0x44,0x28,0x10}}, // ɔ
  {0x0259, {0x18,0x54,0x54,0x54,0x38}}, // ə
  {0x025A, {0x18,0x54,0x54,0x38,0x04}}, // ɚ
  {0x025B, {0x28,0x54,0x54,0x44,0x44}}, // ɛ
  {0x025C, {0x44,0x44,0x54,0x54,0x28}}, // ɜ
  {0x025D, {0x44,0x54,0x54,0x28,0x04}}, // ɝ
  {0x0261, {0x18,0x24,0x64,0x64,0x3C}}, // ɡ
  {0x026A, {0x44,0x44,0x7C,0x44,0x44}}, // ɪ
  {0x026B, {0x10,0x10,0x7F,0x50,0x50}}, // ɫ
  {0x0279, {0x30,0x40,0x40,0x20,0x7C}}, // ɹ
  {0x0283, {0x40,0x40,0x3E,0x01,0x01}}, // ʃ
  {0x028A, {0x04,0x38,0x40,0x38,0x04}}, // ʊ
  {0x028C, {0x60,0x18,0x04,0x18,0x60}}, // ʌ
  {0x0292, {0x44,0x44,0x54,0x4C,0x34}}, // ʒ
  {0x02C8, {0x07,0x07,0,0,0}}, // ˈ
  {0x02CC, {0x70,0x70,0,0,0}}, // ˌ
  {0x02D0, {0x22,0x36,0,0,0}}, // ː
  {0x03B8, {0x3E,0x49,0x49,0x49,0x3E}}, // θ
};

inline const uint8_t* ipaGlyphFind(uint16_t codepoint) {
  // On ESP32, PROGMEM is memory-mapped and can be read directly.
  for (const auto& glyph : IPA_GLYPHS) {
    if (glyph.codepoint == codepoint) return glyph.columns;
  }
  return nullptr;
}

namespace wp_ipa {
constexpr size_t MAX_BYTES = 27;

inline uint16_t next(const char*& text) {
  const auto lead = static_cast<uint8_t>(*text++);
  if (lead < 0x80) return lead;
  const auto tail = static_cast<uint8_t>(*text);
  if (lead < 0xC2 || lead > 0xDF || (tail & 0xC0) != 0x80) return 0;
  ++text;
  return ((lead & 0x1F) << 6) | (tail & 0x3F);
}

inline bool valid(const char* text, size_t length) {
  const char* end = text + length;
  while (text < end) {
    if (end - text == 1 && static_cast<uint8_t>(*text) >= 0x80) return false;
    const uint16_t cp = next(text);
    if (cp >= 0x20 && cp <= 0x7E && cp != '/') continue;
    if (!ipaGlyphFind(cp)) return false;
  }
  return text == end;
}

inline int advance(uint16_t cp) {
  return cp >= 0x02C8 && cp <= 0x02D0 ? 3 : 6;
}

inline int measure(const char* text, int scale = 1) {
  if (!text || !*text || scale <= 0) return 0;
  int width = 0;
  while (*text) width += advance(next(text));
  return (width - 1) * scale;
}

template <typename Draw>
void drawCentered(int x, int w, const char* bare, const Draw& draw) {
  if (!bare || !*bare || w < 14) return;
  // Reserve both slashes, and fit as many complete UTF-8 glyphs as possible.
  const char* end = bare;
  int width = 11;
  while (*end) {
    const char* following = end;
    const int step = advance(next(following));
    if (width + step > w) break;
    width += step;
    end = following;
  }
  if (end == bare) return;
  x += (w - width) / 2;
  draw(x, '/');
  x += 6;
  while (bare < end) {
    const uint16_t cp = next(bare);
    draw(x, cp);
    x += advance(cp);
  }
  draw(x, '/');
}
}
