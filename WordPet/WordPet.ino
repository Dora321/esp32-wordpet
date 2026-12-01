#include <Arduino.h>
#include <Preferences.h>
#include <math.h>
#include "vocab_data.h"
#include "display_st7735.h"
#include "sound.h"
#include "sprites.h"

// ---------------- Hardware Pin Definitions (Xueersi XiaoMiao ESP32) ----------------
constexpr int PIN_BTN_UP    = 2;
constexpr int PIN_BTN_DOWN  = 13;
constexpr int PIN_BTN_LEFT  = 27;
constexpr int PIN_BTN_RIGHT = 35; // input-only, external pull-up
constexpr int PIN_BTN_A     = 34; // input-only, external pull-up
constexpr int PIN_BTN_B     = 12; // strapping pin

constexpr int PIN_LIGHT_ADC = 36;
constexpr int PIN_TEMP_ADC  = 39;

enum BtnId : uint8_t { BTN_UP = 0, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B, BTN_COUNT };
static const int BTN_PINS[BTN_COUNT] = {
  PIN_BTN_UP, PIN_BTN_DOWN, PIN_BTN_LEFT, PIN_BTN_RIGHT, PIN_BTN_A, PIN_BTN_B
};

struct ButtonState {
  bool raw = false;
  bool stable = false;
  bool pressed = false;   // rising edge (just pressed)
  uint32_t lastChange = 0;
  uint32_t pressStart = 0;
};

static ButtonState btns[BTN_COUNT];

void initButtons() {
  pinMode(PIN_BTN_UP,    INPUT_PULLUP);
  pinMode(PIN_BTN_DOWN,  INPUT_PULLUP);
  pinMode(PIN_BTN_LEFT,  INPUT_PULLUP);
  pinMode(PIN_BTN_RIGHT, INPUT);
  pinMode(PIN_BTN_A,     INPUT);
  pinMode(PIN_BTN_B,     INPUT_PULLUP);
}

void pollButtons(uint32_t now) {
  for (int i = 0; i < BTN_COUNT; ++i) {
    bool down = (digitalRead(BTN_PINS[i]) == LOW);
    btns[i].pressed = false;
    if (down != btns[i].raw) {
      btns[i].raw = down;
      btns[i].lastChange = now;
    }
    if ((now - btns[i].lastChange) >= 25 && down != btns[i].stable) {
      btns[i].stable = down;
      if (down) {
        btns[i].pressed = true;
        btns[i].pressStart = now;
      }
    }
  }
}

// ---------------- Sensors (Light + NTC Thermistor) ----------------
static int   sensorLight = 2000;
static float sensorTempC = 24.0f;
static bool  isNightMode = false;
static uint32_t lastSensorMs = 0;

void initSensors() {
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
}

void updateSensors(uint32_t now) {
  if (now - lastSensorMs < 800) return;
  lastSensorMs = now;

  // Light sensor (GPIO36): higher ADC or lower ADC depending on divider;
  // on XiaoMiao light sensor, darker room yields smaller or larger ADC — we smooth it and check threshold.
  int lSum = 0, tSum = 0;
  for (int i = 0; i < 4; ++i) {
    lSum += analogRead(PIN_LIGHT_ADC);
    tSum += analogRead(PIN_TEMP_ADC);
  }
  sensorLight = lSum / 4;
  int tAdc = tSum / 4;

  // Hysteresis for dark/night detection (XiaoMiao LDR: lower value = darker)
  if (!isNightMode && sensorLight < 450) isNightMode = true;
  else if (isNightMode && sensorLight > 650) isNightMode = false;

  // NTC 10k B=3950 voltage divider formula
  if (tAdc > 50 && tAdc < 4045) {
    float v = tAdc * (3.3f / 4095.0f);
    float r = 10000.0f * v / (3.3f - v);
    float temp = 1.0f / (logf(r / 10000.0f) / 3950.0f + 1.0f / 298.15f) - 273.15f;
    if (temp > -20.0f && temp < 80.0f) {
      sensorTempC = sensorTempC * 0.7f + temp * 0.3f;
    }
  }
}

// ---------------- Game State & Persistence ----------------
enum ScreenId : uint8_t {
  SCR_HOME = 0,
  SCR_QUIZ,
  SCR_CARD,
  SCR_INTERACT,
  SCR_STATS,
  SCR_EVOLVE
};

struct PetData {
  uint8_t  level = 1;
  uint16_t exp = 0;
  uint8_t  hunger = 80;    // 0..100
  uint8_t  mood = 85;      // 0..100
  uint16_t coins = 5;      // 小鱼干
  uint16_t totalCorrect = 0;
  uint16_t bestCombo = 0;
  uint8_t  wrongOnlyMode = 0;
  uint8_t  soundOn = 1;
  uint8_t  mastery[VOCAB_COUNT]; // 0=new, 1=seen, 2=familiar, 3=mastered
  uint8_t  wrongs[VOCAB_COUNT];  // mistake count
};

static DisplayST7735 disp;
static SoundEngine   sfx;
static Preferences   prefs;
static PetData       pet;

static ScreenId curScreen = SCR_HOME;
static int      homeTab = 0;       // 0=背词, 1=闪卡, 2=撸猫, 3=图鉴
static int      interactIdx = 0;   // 0=摸摸头, 1=喂鱼干, 2=猫薄荷
static int      statsIdx = 0;      // 0=词库模式, 1=音效, 2=清空存档

static PetMoodAnim petAnim = ANIM_IDLE;
static uint32_t    petAnimUntil = 0;
static uint32_t    lastDecayMs = 0;
static uint32_t    lastPetHeadMs = 0;
static uint32_t    lastBubbleMs = 0;
static char        speechText[40] = "一起背词吧!";
static uint32_t    speechUntil = 0;

// Particles (hearts, stars, fish)
struct Particle {
  float x, y, vx, vy;
  uint8_t type; // 0=heart, 1=star, 2=fish
  uint32_t bornMs;
  uint16_t lifeMs;
  bool active;
};
static Particle particles[10];

void spawnParticle(float x, float y, uint8_t type) {
  for (int i = 0; i < 10; ++i) {
    if (!particles[i].active) {
      particles[i].active = true;
      particles[i].x = x + (int)(esp_random() % 17) - 8;
      particles[i].y = y;
      particles[i].vx = ((int)(esp_random() % 9) - 4) * 0.08f;
      particles[i].vy = -0.55f - (esp_random() % 4) * 0.1f;
      particles[i].type = type;
      particles[i].bornMs = millis();
      particles[i].lifeMs = 950;
      return;
    }
  }
}

void updateParticles(uint32_t now) {
  for (int i = 0; i < 10; ++i) {
    if (!particles[i].active) continue;
    if (now - particles[i].bornMs >= particles[i].lifeMs) {
      particles[i].active = false;
      continue;
    }
    particles[i].x += particles[i].vx;
    particles[i].y += particles[i].vy;
  }
}

void drawParticles() {
  for (int i = 0; i < 10; ++i) {
    if (!particles[i].active) continue;
    int px = (int)particles[i].x;
    int py = (int)particles[i].y;
    if (particles[i].type == 0) drawPixelArt(disp, px, py, ICON_HEART, 8, 7, 1, 1);
    else if (particles[i].type == 1) drawPixelArt(disp, px, py, ICON_STAR, 7, 7, 1, 1);
    else drawPixelArt(disp, px, py, ICON_FISH, 10, 7, 1, 1);
  }
}

// Evolution stage from level
uint8_t getStage(uint8_t lv) {
  if (lv <= 2) return 0; // 词蛋
  if (lv <= 5) return 1; // 幼年小喵
  if (lv <= 9) return 2; // 学霸喵
  return 3;              // 魔法喵
}

const char* getStageName(uint8_t stage) {
  switch (stage) {
    case 0: return "词蛋";
    case 1: return "幼年小喵";
    case 2: return "学霸喵";
    default: return "魔法喵";
  }
}

uint16_t expForNextLevel(uint8_t lv) {
  return 40 + (uint16_t)(lv - 1) * 25;
}

uint16_t countMastered() {
  uint16_t n = 0;
  for (int i = 0; i < VOCAB_COUNT; ++i) if (pet.mastery[i] >= 3) n++;
  return n;
}

uint16_t countWrongWords() {
  uint16_t n = 0;
  for (int i = 0; i < VOCAB_COUNT; ++i) if (pet.wrongs[i] > 0) n++;
  return n;
}

void setSpeech(const char* txt, uint32_t durMs = 3000) {
  strncpy(speechText, txt, sizeof(speechText) - 1);
  speechText[sizeof(speechText) - 1] = '\0';
  speechUntil = millis() + durMs;
}

void setPetAnim(PetMoodAnim a, uint32_t durMs) {
  petAnim = a;
  petAnimUntil = millis() + durMs;
}

// ---------------- Save / Load NVS ----------------
void saveGame() {
  prefs.begin("wordpet", false);
  prefs.putUChar("lv", pet.level);
  prefs.putUShort("exp", pet.exp);
  prefs.putUChar("hun", pet.hunger);
  prefs.putUChar("moo", pet.mood);
  prefs.putUShort("coin", pet.coins);
  prefs.putUShort("ok", pet.totalCorrect);
  prefs.putUShort("cmb", pet.bestCombo);
  prefs.putUChar("wmod", pet.wrongOnlyMode);
  prefs.putUChar("snd", pet.soundOn);
  prefs.putBytes("mast", pet.mastery, VOCAB_COUNT);
  prefs.putBytes("wrg", pet.wrongs, VOCAB_COUNT);
  prefs.end();
}

void loadGame() {
  memset(pet.mastery, 0, sizeof(pet.mastery));
  memset(pet.wrongs, 0, sizeof(pet.wrongs));
  prefs.begin("wordpet", true);
  pet.level = prefs.getUChar("lv", 1);
  pet.exp = prefs.getUShort("exp", 0);
  pet.hunger = prefs.getUChar("hun", 80);
  pet.mood = prefs.getUChar("moo", 85);
  pet.coins = prefs.getUShort("coin", 5);
  pet.totalCorrect = prefs.getUShort("ok", 0);
  pet.bestCombo = prefs.getUShort("cmb", 0);
  pet.wrongOnlyMode = prefs.getUChar("wmod", 0);
  pet.soundOn = prefs.getUChar("snd", 1);
  prefs.getBytes("mast", pet.mastery, VOCAB_COUNT);
  prefs.getBytes("wrg", pet.wrongs, VOCAB_COUNT);
  prefs.end();
  sfx.enabled = (pet.soundOn != 0);
}

void resetGame() {
  pet = PetData{};
  memset(pet.mastery, 0, sizeof(pet.mastery));
  memset(pet.wrongs, 0, sizeof(pet.wrongs));
  sfx.enabled = true;
  saveGame();
}

// Evolution celebration state
static uint8_t  evolveFromStage = 0;
static uint8_t  evolveToStage = 1;
static ScreenId evolveReturnScreen = SCR_HOME;
static uint32_t evolveStartMs = 0;

void addExp(uint16_t amount, uint8_t returnAfterEvolve) {
  uint8_t oldStage = getStage(pet.level);
  pet.exp += amount;
  bool leveled = false;
  while (pet.exp >= expForNextLevel(pet.level) && pet.level < 99) {
    pet.exp -= expForNextLevel(pet.level);
    pet.level++;
    pet.coins += 3;
    pet.hunger = min<int>(100, pet.hunger + 15);
    pet.mood = min<int>(100, pet.mood + 15);
    leveled = true;
  }
  uint8_t newStage = getStage(pet.level);
  if (newStage > oldStage) {
    evolveFromStage = oldStage;
    evolveToStage = newStage;
    evolveReturnScreen = (ScreenId)returnAfterEvolve;
    evolveStartMs = millis();
    curScreen = SCR_EVOLVE;
    sfx.playEvolve();
  } else if (leveled) {
    sfx.playLevelUp();
    setSpeech("升级啦!好棒!", 3500);
  }
}

// ---------------- Smart Word Picker ----------------
static uint16_t lastWordIdx = 0xFFFF;

uint16_t pickSmartWord() {
  uint32_t totalWeight = 0;
  bool useWrongOnly = (pet.wrongOnlyMode != 0) && (countWrongWords() > 0);

  for (int i = 0; i < VOCAB_COUNT; ++i) {
    if (i == lastWordIdx) continue;
    uint16_t w = 0;
    if (useWrongOnly) {
      w = pet.wrongs[i] * 10;
    } else {
      // Unmastered words + wrong words get higher review weight
      if (pet.mastery[i] == 0) w = 8;
      else if (pet.mastery[i] == 1) w = 6;
      else if (pet.mastery[i] == 2) w = 4;
      else w = 1; // already mastered still occasionally reviewed
      w += pet.wrongs[i] * 8;
    }
    totalWeight += w;
  }
  if (totalWeight == 0) return esp_random() % VOCAB_COUNT;

  uint32_t r = esp_random() % totalWeight;
  uint32_t acc = 0;
  for (int i = 0; i < VOCAB_COUNT; ++i) {
    if (i == lastWordIdx) continue;
    uint16_t w = 0;
    if (useWrongOnly) {
      w = pet.wrongs[i] * 10;
    } else {
      if (pet.mastery[i] == 0) w = 8;
      else if (pet.mastery[i] == 1) w = 6;
      else if (pet.mastery[i] == 2) w = 4;
      else w = 1;
      w += pet.wrongs[i] * 8;
    }
    acc += w;
    if (r < acc) {
      lastWordIdx = i;
      return i;
    }
  }
  return 0;
}

// ---------------- Quiz Mode State ----------------
struct QuizState {
  uint16_t wordIdx = 0;
  uint16_t optIdx[4] = {0, 1, 2, 3};
  int      correctSlot = 0;
  int      cursor = 0;
  int      combo = 0;
  bool     answered = false;
  bool     wasCorrect = false;
  uint32_t answerMs = 0;
  char     toast[36] = "";
};
static QuizState quiz;

void nextQuizQuestion() {
  quiz.wordIdx = pickSmartWord();
  quiz.correctSlot = esp_random() % 4;
  quiz.optIdx[quiz.correctSlot] = quiz.wordIdx;
  quiz.cursor = 0;
  quiz.answered = false;
  quiz.toast[0] = '\0';

  for (int slot = 0; slot < 4; ++slot) {
    if (slot == quiz.correctSlot) continue;
    for (int tries = 0; tries < 50; ++tries) {
      uint16_t cand = esp_random() % VOCAB_COUNT;
      bool dup = (cand == quiz.wordIdx);
      for (int k = 0; k < slot; ++k) {
        if (quiz.optIdx[k] == cand) dup = true;
      }
      if (!dup) {
        quiz.optIdx[slot] = cand;
        break;
      }
    }
  }
}

void startQuiz() {
  quiz.combo = 0;
  curScreen = SCR_QUIZ;
  nextQuizQuestion();
}

// ---------------- Flashcard Mode State ----------------
struct CardState {
  uint16_t wordIdx = 0;
  bool     flipped = false;
  uint32_t feedbackUntil = 0;
  char     feedback[24] = "";
};
static CardState card;

void nextFlashcard() {
  card.wordIdx = pickSmartWord();
  card.flipped = false;
  card.feedbackUntil = 0;
  card.feedback[0] = '\0';
}

void startCards() {
  curScreen = SCR_CARD;
  nextFlashcard();
}

// ---------------- Shared Scene Background ----------------
void drawPetRoom(int topY, int bottomY, uint32_t now) {
  int grassY = bottomY - 18;
  uint16_t sky1 = isNightMode ? Col::SKY_NIGHT  : Col::SKY_DAY;
  uint16_t sky2 = isNightMode ? Col::SKY_NIGHT2 : Col::SKY_DAY2;
  uint16_t gr1  = isNightMode ? Col::GRASS_NITE : Col::GRASS_DAY;
  uint16_t gr2  = isNightMode ? Col::GRASS_NDK  : Col::GRASS_DARK;

  int midSky = (topY + grassY) / 2;
  disp.fillRect(0, topY, SCREEN_W, midSky - topY, sky1);
  disp.fillRect(0, midSky, SCREEN_W, grassY - midSky, sky2);

  if (isNightMode) {
    // Twinkling stars + crescent moon
    static const uint8_t sx[] = {14, 38, 62, 108, 128, 146, 26, 94};
    static const uint8_t sy[] = {22, 34, 20, 26,  38,  22,  46, 42};
    for (int i = 0; i < 8; ++i) {
      if (sy[i] < grassY - 3) {
        bool bright = ((now / 400 + i) % 3) != 0;
        disp.pixel(sx[i], sy[i], bright ? Col::YELLOW : Col::WARM_GRAY);
      }
    }
    disp.fillCircle(140, topY + 11, 6, Col::YELLOW);
    disp.fillCircle(143, topY + 9, 5, sky1);
  } else {
    // Warm sun + drifting pixel clouds
    disp.fillCircle(142, topY + 10, 6, Col::YELLOW);
    int c1 = ((now / 180) % (SCREEN_W + 30)) - 20;
    int c2 = (((now / 260) + 85) % (SCREEN_W + 30)) - 20;
    disp.fillRoundRect(c1, topY + 8, 22, 6, Col::WHITE);
    disp.fillRoundRect(c1 + 4, topY + 5, 13, 4, Col::WHITE);
    disp.fillRoundRect(c2, topY + 18, 18, 5, Col::WHITE);
    disp.fillRoundRect(c2 + 4, topY + 15, 10, 4, Col::WHITE);
  }

  // Meadow floor + tufts
  disp.fillRect(0, grassY, SCREEN_W, bottomY - grassY, gr1);
  disp.hline(0, grassY, SCREEN_W, gr2);
  for (int x = 8; x < SCREEN_W; x += 26) {
    disp.pixel(x, grassY + 5, gr2);
    disp.pixel(x + 2, grassY + 4, gr2);
    disp.pixel(x + 12, grassY + 11, gr2);
  }
}

void drawProgressBar(int x, int y, int w, int h, int pct, uint16_t fg, uint16_t bg) {
  pct = constrain(pct, 0, 100);
  disp.fillRoundRect(x, y, w, h, bg);
  int fw = ((w - 2) * pct) / 100;
  if (fw > 0) disp.fillRect(x + 1, y + 1, fw, h - 2, fg);
  disp.roundRect(x, y, w, h, Col::BORDER);
}

// ---------------- Screen Renderers ----------------
void renderHome(uint32_t now) {
  // 1. Top HUD bar (y=0..15)
  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_BG);
  uint8_t stage = getStage(pet.level);
  char lvBuf[28];
  snprintf(lvBuf, sizeof(lvBuf), "Lv.%d %s", pet.level, getStageName(stage));
  disp.drawText(3, 2, lvBuf, Col::YELLOW);

  // Fish coins
  drawPixelArt(disp, 94, 4, ICON_FISH, 10, 7, 1, stage);
  char coinBuf[10];
  snprintf(coinBuf, sizeof(coinBuf), "%d", pet.coins);
  disp.drawAsciiStr(106, 5, coinBuf, Col::CYAN, 1);

  // Live Temp
  char tBuf[10];
  snprintf(tBuf, sizeof(tBuf), "%dC", (int)roundf(sensorTempC));
  disp.drawAsciiStr(129, 5, tBuf, Col::CREAM, 1);

  // Sound indicator dot
  disp.fillCircle(154, 8, 3, sfx.enabled ? Col::GREEN : Col::RED);

  // 2. Pet Room (y=16..81)
  drawPetRoom(16, 82, now);

  // Speech bubble
  if (speechText[0]) {
    int tw = disp.measureUtf8(speechText);
    int bw = min(152, tw + 10);
    int bx = (SCREEN_W - bw) / 2;
    disp.fillRoundRect(bx, 18, bw, 16, Col::CREAM);
    disp.roundRect(bx, 18, bw, 16, Col::DARK_TEXT);
    disp.fillRect(78, 33, 4, 3, Col::CREAM);
    disp.drawText(bx + (bw - tw) / 2, 20, speechText, Col::DARK_TEXT);
  }

  // Pet sprite animation
  PetMoodAnim anim = petAnim;
  if (now >= petAnimUntil) {
    if (isNightMode) anim = ANIM_SLEEP;
    else if (pet.hunger < 25 || pet.mood < 25) anim = ANIM_SAD;
    else anim = ANIM_IDLE;
  }
  drawPet(disp, 80, 77, stage, anim, now, 2);
  drawParticles();

  // 3. Stats panel (y=82..108)
  disp.fillRect(0, 82, SCREEN_W, 27, Col::PANEL_BG);
  disp.hline(0, 82, SCREEN_W, Col::BORDER);

  disp.drawText(3, 84, "饱食", Col::ORANGE);
  drawProgressBar(29, 86, 48, 8, pet.hunger, pet.hunger < 25 ? Col::RED : Col::ORANGE, Col::PANEL_CARD);

  disp.drawText(82, 84, "心情", Col::PINK);
  drawProgressBar(108, 86, 49, 8, pet.mood, pet.mood < 25 ? Col::RED : Col::PINK, Col::PANEL_CARD);

  disp.drawText(3, 97, "经验", Col::CYAN);
  int expPct = (pet.exp * 100) / max<uint16_t>(1, expForNextLevel(pet.level));
  drawProgressBar(29, 99, 84, 7, expPct, Col::CYAN, Col::PANEL_CARD);

  char mBuf[16];
  snprintf(mBuf, sizeof(mBuf), "%d/%d", countMastered(), VOCAB_COUNT);
  disp.drawAsciiStr(117, 99, mBuf, Col::WARM_GRAY, 1);

  // 4. Bottom 4-Tab Bar (y=109..127)
  disp.fillRect(0, 109, SCREEN_W, 19, Col::PANEL_CARD);
  disp.hline(0, 109, SCREEN_W, Col::BORDER);
  static const char* const TABS[4] = {"背词", "闪卡", "撸猫", "图鉴"};
  for (int i = 0; i < 4; ++i) {
    int tx = i * 40;
    if (i == homeTab) {
      disp.fillRoundRect(tx + 2, 111, 36, 16, Col::PANEL_SEL);
      disp.roundRect(tx + 2, 111, 36, 16, Col::YELLOW);
      disp.drawText(tx + 8, 113, TABS[i], Col::YELLOW);
    } else {
      disp.drawText(tx + 8, 113, TABS[i], Col::CREAM);
    }
  }
}

void renderQuiz(uint32_t now) {
  disp.clear(Col::PANEL_BG);

  // Header
  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  bool wrongOnly = (pet.wrongOnlyMode != 0) && (countWrongWords() > 0);
  disp.drawText(4, 2, wrongOnly ? "错词强化" : "背词喂食", wrongOnly ? Col::ORANGE : Col::CYAN);

  if (quiz.combo >= 2) {
    char cb[16];
    snprintf(cb, sizeof(cb), "%d连击!", quiz.combo);
    int w = disp.measureUtf8(cb);
    disp.drawText(SCREEN_W - w - 4, 2, cb, Col::YELLOW);
  } else {
    char cb[12];
    snprintf(cb, sizeof(cb), "Lv.%d", pet.level);
    disp.drawAsciiStr(SCREEN_W - 30, 4, cb, Col::WARM_GRAY, 1);
  }

  // English Word Card (y=17..45)
  const VocabWord& w = VOCAB_LIST[quiz.wordIdx];
  disp.fillRoundRect(4, 17, 152, 29, Col::PANEL_CARD);
  disp.roundRect(4, 17, 152, 29, Col::BORDER);

  // Mastery stars top-left
  uint8_t m = pet.mastery[quiz.wordIdx];
  for (int s = 0; s < 3; ++s) {
    disp.fillRect(9 + s * 6, 20, 4, 4, (s < m) ? Col::YELLOW : rgb565(64, 72, 96));
  }
  // Part of speech top-right
  int posW = strlen(w.pos) * 6;
  disp.drawAsciiStr(152 - posW - 4, 20, w.pos, Col::CYAN, 1);

  // English word centered
  int len = strlen(w.en);
  int scale = (len <= 11) ? 2 : 1;
  int wordY = (scale == 2) ? 28 : 32;
  disp.drawAsciiCentered(wordY, w.en, Col::WHITE, scale);

  // 4 Chinese Options (y=48..111, each box 15px tall so 12px glyphs sit cleanly inside borders)
  static const char* const TAGS[4] = {"A", "B", "C", "D"};
  for (int i = 0; i < 4; ++i) {
    int ry = 48 + i * 16;
    uint16_t bg = Col::PANEL_CARD;
    uint16_t bd = rgb565(56, 68, 100);
    uint16_t fg = Col::CREAM;

    if (quiz.answered) {
      if (i == quiz.correctSlot) {
        bg = Col::DARK_GREEN; bd = Col::GREEN; fg = Col::WHITE;
      } else if (i == quiz.cursor && !quiz.wasCorrect) {
        bg = Col::DARK_RED; bd = Col::RED; fg = Col::WHITE;
      }
    } else if (i == quiz.cursor) {
      bg = Col::PANEL_SEL; bd = Col::YELLOW; fg = Col::YELLOW;
    }

    disp.fillRoundRect(4, ry, 152, 15, bg);
    disp.roundRect(4, ry, 152, 15, bd);
    disp.drawAsciiStr(9, ry + 4, TAGS[i], bd, 1);
    disp.drawText(20, ry + 2, VOCAB_LIST[quiz.optIdx[i]].cn, fg);
  }

  // Footer / Feedback bar (y=113..127)
  if (quiz.answered) {
    disp.fillRect(0, 113, SCREEN_W, 15, quiz.wasCorrect ? Col::DARK_GREEN : Col::DARK_RED);
    disp.drawTextCentered(115, quiz.toast, Col::WHITE);
  } else {
    disp.drawTextCentered(115, "上下选 A确认 B返回", Col::WARM_GRAY);
  }
}

void renderCard(uint32_t now) {
  disp.clear(Col::PANEL_BG);

  // Header
  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawText(4, 1, "单词闪卡", Col::PURPLE);
  char idxBuf[16];
  snprintf(idxBuf, sizeof(idxBuf), "%d/%d", countMastered(), VOCAB_COUNT);
  disp.drawAsciiStr(SCREEN_W - 44, 4, idxBuf, Col::WARM_GRAY, 1);

  const VocabWord& w = VOCAB_LIST[card.wordIdx];

  // Flashcard container (y=19..106)
  disp.fillRoundRect(8, 19, 144, 86, Col::PANEL_CARD);
  disp.roundRect(8, 19, 144, 86, card.flipped ? Col::YELLOW : Col::PURPLE);

  // Mastery stars
  uint8_t m = pet.mastery[card.wordIdx];
  for (int s = 0; s < 3; ++s) {
    drawPixelArt(disp, 14 + s * 10, 23, ICON_STAR, 7, 7, 1, (s < m) ? 3 : 0);
    if (s >= m) disp.fillRect(14 + s * 10, 23, 7, 7, Col::PANEL_CARD);
    if (s >= m) disp.rect(15 + s * 10, 24, 5, 5, Col::BORDER);
  }
  disp.drawAsciiStr(120, 25, w.pos, Col::CYAN, 1);

  // Word
  int scale = (strlen(w.en) <= 10) ? 2 : 1;
  disp.drawAsciiCentered(scale == 2 ? 38 : 42, w.en, Col::WHITE, scale);

  // Divider
  disp.hline(18, 62, 124, Col::BORDER);

  if (!card.flipped) {
    bool pulse = ((now / 450) % 2) == 0;
    disp.drawTextCentered(76, "按A翻开释义", pulse ? Col::YELLOW : Col::WARM_GRAY);
  } else {
    disp.drawTextCentered(71, w.cn, Col::YELLOW);
    if (now < card.feedbackUntil && card.feedback[0]) {
      disp.drawTextCentered(88, card.feedback, Col::GREEN);
    } else {
      disp.drawTextCentered(88, "A认识  右不熟", Col::CYAN);
    }
  }

  // Footer
  disp.drawTextCentered(112, card.flipped ? "A认识 右不熟 B返回" : "A翻卡 上下换词 B返", Col::WARM_GRAY);
}

void renderInteract(uint32_t now) {
  // Mini pet room top half (y=0..69)
  drawPetRoom(0, 69, now);

  // Top coin pill
  disp.fillRoundRect(4, 4, 52, 13, Col::PANEL_BG);
  drawPixelArt(disp, 8, 7, ICON_FISH, 10, 7, 1, 1);
  char cBuf[12];
  snprintf(cBuf, sizeof(cBuf), "x%d", pet.coins);
  disp.drawAsciiStr(21, 7, cBuf, Col::YELLOW, 1);

  // Speech bubble right side
  if (speechText[0] && now < speechUntil) {
    int tw = disp.measureUtf8(speechText);
    int bw = min(98, tw + 8);
    disp.fillRoundRect(SCREEN_W - bw - 4, 4, bw, 15, Col::CREAM);
    disp.drawText(SCREEN_W - bw, 6, speechText, Col::DARK_TEXT);
  }

  PetMoodAnim anim = (now < petAnimUntil) ? petAnim : (isNightMode ? ANIM_SLEEP : ANIM_IDLE);
  drawPet(disp, 80, 65, getStage(pet.level), anim, now, 2);
  drawParticles();

  // Action menu bottom half (y=69..127)
  disp.fillRect(0, 69, SCREEN_W, 59, Col::PANEL_BG);
  disp.hline(0, 69, SCREEN_W, Col::BORDER);

  static const char* const NAMES[3] = {"摸摸头", "喂小鱼干", "猫薄荷"};
  static const char* const DESCS[3] = {"免费 +心情", "2鱼 +30饱食", "4鱼 +心情+EXP"};

  for (int i = 0; i < 3; ++i) {
    int ry = 73 + i * 17;
    bool sel = (i == interactIdx);
    disp.fillRoundRect(5, ry, 150, 16, sel ? Col::PANEL_SEL : Col::PANEL_CARD);
    disp.roundRect(5, ry, 150, 16, sel ? Col::YELLOW : Col::BORDER);
    disp.drawText(10, ry + 2, NAMES[i], sel ? Col::YELLOW : Col::WHITE);
    int dw = disp.measureUtf8(DESCS[i]);
    disp.drawText(150 - dw, ry + 2, DESCS[i], sel ? Col::CYAN : Col::WARM_GRAY);
  }
}

void renderStats(uint32_t now) {
  disp.clear(Col::PANEL_BG);

  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawText(4, 2, "成长图鉴与设置", Col::YELLOW);

  // Stats overview card (y=18..68)
  disp.fillRoundRect(4, 18, 152, 50, Col::PANEL_CARD);
  disp.roundRect(4, 18, 152, 50, Col::BORDER);

  char line1[40], line2[40], line3[40];
  snprintf(line1, sizeof(line1), "已掌握:%d/%d 错词:%d", countMastered(), VOCAB_COUNT, countWrongWords());
  snprintf(line2, sizeof(line2), "总答对:%d 最高连击:%d", pet.totalCorrect, pet.bestCombo);
  snprintf(line3, sizeof(line3), "室温:%.1fC 光照:%s", sensorTempC, isNightMode ? "暗" : "亮");
  disp.drawText(8, 21, line1, Col::GREEN);
  disp.drawText(8, 36, line2, Col::CYAN);
  disp.drawText(8, 51, line3, Col::CREAM);

  // 3 Interactive settings rows (y=72..122)
  const char* rowTxt[3];
  rowTxt[0] = pet.wrongOnlyMode ? "词库: 错词本" : "词库: 全词库";
  rowTxt[1] = sfx.enabled ? "音效: 开" : "音效: 关";
  rowTxt[2] = "长按A清空存档";

  for (int i = 0; i < 3; ++i) {
    int ry = 72 + i * 17;
    bool sel = (i == statsIdx);
    disp.fillRoundRect(4, ry, 152, 16, sel ? Col::PANEL_SEL : Col::PANEL_CARD);
    disp.roundRect(4, ry, 152, 16, sel ? Col::YELLOW : Col::BORDER);
    disp.drawText(10, ry + 2, rowTxt[i], (i == 2 && sel) ? Col::RED : (sel ? Col::YELLOW : Col::CREAM));
  }

  // Long-press progress bar when holding A on reset row
  if (statsIdx == 2 && btns[BTN_A].stable) {
    uint32_t held = now - btns[BTN_A].pressStart;
    int pct = min<int>(100, (held * 100) / 1500);
    drawProgressBar(96, 110, 56, 7, pct, Col::RED, Col::PANEL_BG);
  }
}

void renderEvolve(uint32_t now) {
  disp.clear(Col::SKY_NIGHT);

  // Twinkling celebration stars
  for (int i = 0; i < 12; ++i) {
    int sx = (i * 37 + (now / 40)) % (SCREEN_W - 8);
    int sy = (i * 23 + (i % 3) * 15) % (SCREEN_H - 20);
    if (((now / 150) + i) % 2 == 0) {
      drawPixelArt(disp, sx, sy, ICON_STAR, 7, 7, 1, 3);
    }
  }

  disp.drawTextCentered(8, "恭喜!宠物进化啦!", Col::YELLOW);

  bool flashOld = ((now - evolveStartMs) < 1200) && (((now / 120) % 2) == 0);
  uint8_t showStage = flashOld ? evolveFromStage : evolveToStage;
  drawPet(disp, 80, 82, showStage, ANIM_HAPPY, now, 2);

  char msg[36];
  snprintf(msg, sizeof(msg), "新形态: %s", getStageName(evolveToStage));
  disp.drawTextCentered(90, msg, Col::CYAN);

  if (now - evolveStartMs > 1200) {
    disp.drawTextCentered(110, "按A继续冒险", Col::CREAM);
  }
}

// ---------------- Logic Handlers ----------------
void handleHome(uint32_t now) {
  if (btns[BTN_LEFT].pressed)  { homeTab = (homeTab + 3) % 4; sfx.playMove(); }
  if (btns[BTN_RIGHT].pressed) { homeTab = (homeTab + 1) % 4; sfx.playMove(); }
  if (btns[BTN_B].pressed) {
    sfx.enabled = !sfx.enabled;
    pet.soundOn = sfx.enabled ? 1 : 0;
    if (sfx.enabled) sfx.playSelect();
    setSpeech(sfx.enabled ? "音效开!" : "音效关!", 1800);
    saveGame();
  }
  if (btns[BTN_A].pressed) {
    sfx.playSelect();
    if (homeTab == 0) startQuiz();
    else if (homeTab == 1) startCards();
    else if (homeTab == 2) { curScreen = SCR_INTERACT; interactIdx = 0; }
    else { curScreen = SCR_STATS; statsIdx = 0; }
  }

  // Periodic cute contextual pet speech
  if (now > speechUntil && now - lastBubbleMs > 5000) {
    lastBubbleMs = now;
    if (pet.hunger < 30) setSpeech("肚子饿了,背词喂我!", 4000);
    else if (isNightMode) setSpeech("天黑啦,晚安喵~", 4000);
    else if (sensorTempC > 29.0f) setSpeech("好暖和喵~", 3500);
    else if (sensorTempC < 16.0f) setSpeech("有点凉喵~", 3500);
    else {
      static const char* const QUOTES[] = {
        "一起背词吧!", "今天也要加油!", "想吃小鱼干~", "元气满满喵!", "点背词喂我哦!"
      };
      setSpeech(QUOTES[esp_random() % 5], 3500);
    }
  }
}

void handleQuiz(uint32_t now) {
  if (btns[BTN_B].pressed) {
    sfx.playBack();
    curScreen = SCR_HOME;
    saveGame();
    return;
  }

  if (quiz.answered) {
    uint32_t waitMs = quiz.wasCorrect ? 850 : 1500;
    if ((now - quiz.answerMs >= waitMs) || btns[BTN_A].pressed) {
      nextQuizQuestion();
    }
    return;
  }

  if (btns[BTN_UP].pressed)   { quiz.cursor = (quiz.cursor + 3) % 4; sfx.playMove(); }
  if (btns[BTN_DOWN].pressed) { quiz.cursor = (quiz.cursor + 1) % 4; sfx.playMove(); }

  if (btns[BTN_A].pressed) {
    quiz.answered = true;
    quiz.answerMs = now;
    if (quiz.cursor == quiz.correctSlot) {
      quiz.wasCorrect = true;
      quiz.combo++;
      pet.totalCorrect++;
      if (quiz.combo > pet.bestCombo) pet.bestCombo = quiz.combo;

      // Update word mastery & clear mistakes
      if (pet.mastery[quiz.wordIdx] < 3) pet.mastery[quiz.wordIdx]++;
      if (pet.wrongs[quiz.wordIdx] > 0) pet.wrongs[quiz.wordIdx]--;

      // Rewards scale with combo!
      uint16_t gainExp = 12 + min(quiz.combo, 5) * 3;
      uint16_t gainFish = (quiz.combo >= 3) ? 2 : 1;
      pet.hunger = min<int>(100, pet.hunger + 16);
      pet.mood   = min<int>(100, pet.mood + 10);
      pet.coins += gainFish;

      snprintf(quiz.toast, sizeof(quiz.toast), "答对了! +%d经验 +%d鱼", gainExp, gainFish);
      if (quiz.combo >= 3) sfx.playCombo(); else sfx.playCorrect();
      setPetAnim(ANIM_HAPPY, 2200);
      setSpeech("你真棒喵!", 2500);
      addExp(gainExp, SCR_QUIZ);
    } else {
      quiz.wasCorrect = false;
      quiz.combo = 0;
      if (pet.wrongs[quiz.wordIdx] < 9) pet.wrongs[quiz.wordIdx]++;
      if (pet.mastery[quiz.wordIdx] > 0) pet.mastery[quiz.wordIdx]--;
      pet.mood = (pet.mood > 6) ? (pet.mood - 6) : 0;

      snprintf(quiz.toast, sizeof(quiz.toast), "答错了! 再记一遍");
      sfx.playWrong();
      setPetAnim(ANIM_SAD, 2000);
      setSpeech("别灰心,再来!", 2500);
    }
    saveGame();
  }
}

void handleCard(uint32_t now) {
  if (btns[BTN_B].pressed) {
    sfx.playBack();
    curScreen = SCR_HOME;
    saveGame();
    return;
  }

  if (!card.flipped) {
    if (btns[BTN_A].pressed) {
      card.flipped = true;
      sfx.playSelect();
    } else if (btns[BTN_UP].pressed || btns[BTN_DOWN].pressed) {
      sfx.playMove();
      nextFlashcard();
    }
  } else {
    if (btns[BTN_A].pressed || btns[BTN_LEFT].pressed) {
      // Knew it!
      if (pet.mastery[card.wordIdx] < 3) pet.mastery[card.wordIdx]++;
      if (pet.wrongs[card.wordIdx] > 0) pet.wrongs[card.wordIdx]--;
      pet.mood = min<int>(100, pet.mood + 5);
      pet.hunger = min<int>(100, pet.hunger + 4);
      sfx.playCorrect();
      addExp(6, SCR_CARD);
      saveGame();
      if (curScreen == SCR_CARD) nextFlashcard();
    } else if (btns[BTN_RIGHT].pressed || btns[BTN_DOWN].pressed) {
      // Unfamiliar -> boost review priority
      if (pet.wrongs[card.wordIdx] < 9) pet.wrongs[card.wordIdx]++;
      sfx.playMove();
      saveGame();
      nextFlashcard();
    }
  }
}

void handleInteract(uint32_t now) {
  if (btns[BTN_B].pressed) { sfx.playBack(); curScreen = SCR_HOME; return; }
  if (btns[BTN_UP].pressed)   { interactIdx = (interactIdx + 2) % 3; sfx.playMove(); }
  if (btns[BTN_DOWN].pressed) { interactIdx = (interactIdx + 1) % 3; sfx.playMove(); }

  if (btns[BTN_A].pressed) {
    if (interactIdx == 0) {
      // Pet head
      if (now - lastPetHeadMs >= 5000) {
        lastPetHeadMs = now;
        pet.mood = min<int>(100, pet.mood + 10);
        saveGame();
      }
      sfx.playPurr();
      setPetAnim(ANIM_HAPPY, 1800);
      setSpeech("呼噜呼噜~", 2000);
      for (int i = 0; i < 3; ++i) spawnParticle(80, 42, 0);
    } else if (interactIdx == 1) {
      // Feed fish (2 coins)
      if (pet.coins >= 2) {
        pet.coins -= 2;
        pet.hunger = min<int>(100, pet.hunger + 30);
        pet.mood = min<int>(100, pet.mood + 5);
        sfx.playEat();
        setPetAnim(ANIM_EAT, 2000);
        setSpeech("吃饱啦喵!", 2200);
        for (int i = 0; i < 3; ++i) spawnParticle(80, 45, 2);
        saveGame();
      } else {
        sfx.playWrong();
        setSpeech("鱼干不足,快背词!", 2200);
      }
    } else if (interactIdx == 2) {
      // Catnip (4 coins)
      if (pet.coins >= 4) {
        pet.coins -= 4;
        pet.mood = min<int>(100, pet.mood + 30);
        sfx.playCombo();
        setPetAnim(ANIM_HAPPY, 2200);
        setSpeech("好开心喵!", 2200);
        for (int i = 0; i < 4; ++i) spawnParticle(80, 40, 1);
        addExp(15, SCR_INTERACT);
        saveGame();
      } else {
        sfx.playWrong();
        setSpeech("鱼干不足,快背词!", 2200);
      }
    }
  }
}

void handleStats(uint32_t now) {
  if (btns[BTN_B].pressed) { sfx.playBack(); curScreen = SCR_HOME; return; }
  if (btns[BTN_UP].pressed)   { statsIdx = (statsIdx + 2) % 3; sfx.playMove(); }
  if (btns[BTN_DOWN].pressed) { statsIdx = (statsIdx + 1) % 3; sfx.playMove(); }

  if (btns[BTN_A].pressed) {
    if (statsIdx == 0) {
      pet.wrongOnlyMode = pet.wrongOnlyMode ? 0 : 1;
      sfx.playSelect();
      saveGame();
    } else if (statsIdx == 1) {
      sfx.enabled = !sfx.enabled;
      pet.soundOn = sfx.enabled ? 1 : 0;
      if (sfx.enabled) sfx.playSelect();
      saveGame();
    }
  }

  // Hold A for 1.5s on row 2 to wipe save
  if (statsIdx == 2 && btns[BTN_A].stable && (now - btns[BTN_A].pressStart >= 1500)) {
    resetGame();
    sfx.playBack();
    setSpeech("已重置存档!", 2500);
    curScreen = SCR_HOME;
  }
}

void handleEvolve(uint32_t now) {
  if ((now - evolveStartMs > 1200) && (btns[BTN_A].pressed || btns[BTN_B].pressed)) {
    sfx.playSelect();
    curScreen = evolveReturnScreen;
    if (curScreen == SCR_QUIZ) nextQuizQuestion();
    else if (curScreen == SCR_CARD) nextFlashcard();
  }
}

// ---------------- Main Setup & Loop ----------------
void setup() {
  Serial.begin(115200);
  delay(80);
  Serial.println("\n[WordPet] Booting Xueersi XiaoMiao ESP32...");

  initButtons();
  initSensors();
  sfx.begin();
  loadGame();
  disp.begin();

  // Welcome splash
  disp.clear(Col::PANEL_BG);
  drawPet(disp, 80, 68, getStage(pet.level), ANIM_HAPPY, millis(), 2);
  disp.drawTextCentered(76, "词宠 WordPet", Col::YELLOW);
  disp.drawTextCentered(96, "背单词 养小喵", Col::CYAN);
  disp.show();
  sfx.playBoot();

  uint32_t t0 = millis();
  while (millis() - t0 < 1100) {
    sfx.update();
    delay(10);
  }
  lastDecayMs = millis();
  Serial.printf("[WordPet] Ready! Lv.%d EXP:%d Coins:%d Mastered:%d/%d\n",
                pet.level, pet.exp, pet.coins, countMastered(), VOCAB_COUNT);
}

void loop() {
  uint32_t now = millis();
  pollButtons(now);
  sfx.update();
  updateSensors(now);
  updateParticles(now);

  // Gentle hunger/mood decay every 90 seconds so pet stays alive & needs feeding via vocab!
  if (now - lastDecayMs >= 90000) {
    lastDecayMs = now;
    if (pet.hunger > 0) pet.hunger--;
    if (pet.hunger < 30 && pet.mood > 0) pet.mood--;
    saveGame();
  }

  switch (curScreen) {
    case SCR_HOME:     handleHome(now);     renderHome(now);     break;
    case SCR_QUIZ:     handleQuiz(now);     renderQuiz(now);     break;
    case SCR_CARD:     handleCard(now);     renderCard(now);     break;
    case SCR_INTERACT: handleInteract(now); renderInteract(now); break;
    case SCR_STATS:    handleStats(now);    renderStats(now);    break;
    case SCR_EVOLVE:   handleEvolve(now);   renderEvolve(now);   break;
  }

  disp.show();
  delay(25); // ~30-35 FPS smooth animation
}
