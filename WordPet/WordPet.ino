#include <Arduino.h>
#include <math.h>
#include <string.h>

#include "vocab_data.h"
#include "display_st7735.h"
#include "sound.h"
#include "sprites.h"
#include "monsters.h"
#include "juice.h"
#include "input_v2.h"
#include "wordpet_engine.h"
#include "storage_v2.h"

// ---------------- Hardware Sensors (Xueersi XiaoMiao ESP32) ----------------
constexpr int PIN_LIGHT_ADC = 36;
constexpr int PIN_TEMP_ADC  = 39;

static int      sensorLight  = 2000;
static float    sensorTempC  = 24.0f;
static bool     isNightMode  = false;
static uint32_t lastSensorMs = 0;

void initSensors() {
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
}

void updateSensors(uint32_t now) {
  if (now - lastSensorMs < 800) return;
  lastSensorMs = now;

  int lSum = 0, tSum = 0;
  for (int i = 0; i < 4; ++i) {
    lSum += analogRead(PIN_LIGHT_ADC);
    tSum += analogRead(PIN_TEMP_ADC);
  }
  sensorLight = lSum / 4;
  int tAdc = tSum / 4;

  if (!isNightMode && sensorLight < 450) isNightMode = true;
  else if (isNightMode && sensorLight > 650) isNightMode = false;

  if (tAdc > 50 && tAdc < 4045) {
    float v = tAdc * (3.3f / 4095.0f);
    float r = 10000.0f * v / (3.3f - v);
    float temp = 1.0f / (logf(r / 10000.0f) / 3950.0f + 1.0f / 298.15f) - 273.15f;
    if (temp > -20.0f && temp < 80.0f) {
      sensorTempC = sensorTempC * 0.7f + temp * 0.3f;
    }
  }
}

// ---------------- Core Subsystems ----------------
static DisplayST7735 disp;
static SoundEngine   sfx;
static InputV2       input;
static JuiceEngine   juice;
static WordPetEngine engine;
static StorageV2     storage;
static uint32_t      vocabPackCrc = 0;

uint32_t wpRng() {
  return esp_random();
}

uint32_t computePackCrc() {
  uint32_t crc = 0x12345678u;
  for (uint16_t i = 0; i < VOCAB_COUNT; ++i) {
    const VocabWord& w = VOCAB_LIST[i];
    crc ^= wpCrc32(reinterpret_cast<const uint8_t*>(w.en), strlen(w.en));
    crc = (crc << 5) | (crc >> 27);
    crc ^= wpCrc32(reinterpret_cast<const uint8_t*>(w.cnShort), strlen(w.cnShort)) ^ w.posId;
  }
  return crc;
}

// ---------------- Screen & UI State ----------------
enum ScreenId : uint8_t {
  SCR_HOME = 0,
  SCR_NEW_INTRO,
  SCR_QUIZ,
  SCR_SUMMARY,
  SCR_CARD,
  SCR_SHOP,
  SCR_STATS,
  SCR_EVOLVE,
  SCR_SCREENSAVER
};

static ScreenId curScreen       = SCR_HOME;
static int      homeTab         = 0; // 0=远征, 1=闪卡, 2=商店, 3=图鉴
static int      shopIdx         = 0; // 0..3
static int      statsPage       = 0; // 0=成长/词盒, 1=设置/自由练
static int      settingsIdx     = 0; // 0..5

static PetMoodAnim petAnim      = ANIM_IDLE;
static uint32_t    petAnimUntil = 0;
static uint32_t    lastPetHeadMs = 0;
static uint32_t    lastBubbleMs  = 0;
static uint32_t    lastUptimeTickMs = 0;
static char        speechText[48] = "出发每日远征吧!";
static uint32_t    speechUntil    = 0;
static bool        screensaverLowFreq = false;

static constexpr uint32_t SCREENSAVER_IDLE_MS = 90000;

// Particles on Home / Shop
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
      particles[i] = {
        x + static_cast<int>(esp_random() % 17) - 8, y,
        (static_cast<int>(esp_random() % 9) - 4) * 0.08f,
        -0.55f - (esp_random() % 4) * 0.1f,
        type, millis(), 950, true
      };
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
    int px = static_cast<int>(particles[i].x);
    int py = static_cast<int>(particles[i].y);
    if (particles[i].type == 0) drawPixelArt(disp, px, py, ICON_HEART, 8, 7, 1, 1);
    else if (particles[i].type == 1) drawPixelArt(disp, px, py, ICON_STAR, 7, 7, 1, 1);
    else drawPixelArt(disp, px, py, ICON_FISH, 10, 7, 1, 1);
  }
}

const char* getStageName(uint8_t stage) {
  switch (stage) {
    case 0: return "词蛋";
    case 1: return "幼年小喵";
    case 2: return "学霸喵";
    default: return "魔法喵";
  }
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

// ---------------- Quiz Runtime State ----------------
struct QuizView {
  uint16_t     wordIdx = 0;
  QuestionType qType = Q_EN_TO_CN;
  char         promptText[24] = "";
  char         optText[4][24]{};
  uint8_t      slotToOpt[4] = {0, 1, 2, 3}; // indexed by CrossSlot (UP, RIGHT, DOWN, LEFT)
  uint8_t      correctSlot = 0;
  bool         fallbackList = false;
  int          listCursor = 0;

  bool         answered = false;
  bool         wasCorrect = false;
  bool         wasDontKnow = false;
  uint8_t      chosenSlot = 0;
  uint32_t     answeredAt = 0;
  bool         monsterHurt = false;
  bool         monsterTamed = false;
  uint8_t      shownHp = 1;
  uint8_t      shownMaxHp = 1;
  uint8_t      shownCombo = 0;
  uint32_t     feverUntil = 0;
  char         statusMsg[36] = "";
  uint16_t     statusCol = Col::WARM_GRAY;
};
static QuizView qv;

// Evolution celebration state
static uint8_t  evolveFromStage = 0;
static uint8_t  evolveToStage = 1;
static ScreenId evolveReturnScreen = SCR_HOME;
static uint32_t evolveStartMs = 0;

// Flashcard deck view state
static bool     cardFlipped = false;
static uint32_t cardFeedbackUntil = 0;
static char     cardFeedback[28] = "";

// ---------------- Quiz Question Preparation ----------------
void prepareCurrentQuestion(uint32_t now) {
  const ExpeditionItem* item = engine.currentItem();
  if (!item) {
    curScreen = engine.expeditionFinished ? SCR_SUMMARY : SCR_HOME;
    return;
  }

  // Show new-word intro flashcard once before fighting a 3-HP new monster
  if (engine.mode == WordPetEngine::DAILY_EXPEDITION && item->isNew && !item->flashcardDone) {
    curScreen = SCR_NEW_INTRO;
    input.lockCross(now, 250);
    return;
  }

  curScreen = SCR_QUIZ;
  qv.wordIdx = item->wordIdx;
  qv.qType = engine.currentQuestionType();
  qv.answered = false;
  qv.wasCorrect = false;
  qv.wasDontKnow = false;
  qv.monsterHurt = false;
  qv.monsterTamed = false;
  qv.shownHp = item->hp;
  qv.shownMaxHp = item->maxHp;
  qv.listCursor = 0;
  strncpy(qv.statusMsg, "方向选 A不会 B退", sizeof(qv.statusMsg) - 1);
  qv.statusCol = Col::WARM_GRAY;

  const VocabWord& w = VOCAB_LIST[qv.wordIdx];
  uint16_t widths[4] = {0, 0, 0, 0};

  if (qv.qType == Q_EN_TO_CN) {
    strncpy(qv.promptText, w.en, sizeof(qv.promptText) - 1);
    qv.promptText[sizeof(qv.promptText) - 1] = '\0';

    strncpy(qv.optText[0], w.cnShort, sizeof(qv.optText[0]) - 1);
    for (int i = 0; i < 3; ++i) {
      uint16_t dIdx = w.distractors[i] < VOCAB_COUNT ? w.distractors[i] : ((qv.wordIdx + i + 1) % VOCAB_COUNT);
      strncpy(qv.optText[i + 1], VOCAB_LIST[dIdx].cnShort, sizeof(qv.optText[i + 1]) - 1);
    }
    for (int i = 0; i < 4; ++i) {
      qv.optText[i][sizeof(qv.optText[i]) - 1] = '\0';
      widths[i] = static_cast<uint16_t>(disp.measureUtf8(qv.optText[i]));
    }
    assignCrossSlots(widths, 0, wpRng, qv.slotToOpt, qv.correctSlot, qv.fallbackList, 120);
  } else if (qv.qType == Q_CN_TO_EN) {
    strncpy(qv.promptText, w.cnFull, sizeof(qv.promptText) - 1);
    qv.promptText[sizeof(qv.promptText) - 1] = '\0';

    strncpy(qv.optText[0], w.en, sizeof(qv.optText[0]) - 1);
    for (int i = 0; i < 3; ++i) {
      uint16_t dIdx = w.distractors[i] < VOCAB_COUNT ? w.distractors[i] : ((qv.wordIdx + i + 1) % VOCAB_COUNT);
      strncpy(qv.optText[i + 1], VOCAB_LIST[dIdx].en, sizeof(qv.optText[i + 1]) - 1);
    }
    for (int i = 0; i < 4; ++i) {
      qv.optText[i][sizeof(qv.optText[i]) - 1] = '\0';
      widths[i] = static_cast<uint16_t>(strlen(qv.optText[i]) * 6);
    }
    assignCrossSlots(widths, 0, wpRng, qv.slotToOpt, qv.correctSlot, qv.fallbackList, 72);
  } else {
    // Q_FILL_BLANK: show word with blankPos replaced by '_' and 4 letter options
    strncpy(qv.promptText, w.en, sizeof(qv.promptText) - 1);
    qv.promptText[sizeof(qv.promptText) - 1] = '\0';
    size_t len = strlen(qv.promptText);
    uint8_t bp = (w.blankPos < len) ? w.blankPos : (len > 1 ? 1 : 0);
    char correctCh = qv.promptText[bp];
    qv.promptText[bp] = '_';

    qv.optText[0][0] = correctCh; qv.optText[0][1] = '\0';
    for (int i = 0; i < 3; ++i) {
      qv.optText[i + 1][0] = w.blankWrong[i];
      qv.optText[i + 1][1] = '\0';
    }
    for (int i = 0; i < 4; ++i) widths[i] = 12;
    assignCrossSlots(widths, 0, wpRng, qv.slotToOpt, qv.correctSlot, qv.fallbackList, 72);
  }

  input.lockCross(now, 250);
}

void beginDailyExpedition(uint32_t now) {
  uint16_t n = engine.startDailyExpedition(VOCAB_COUNT, wpRng);
  if (n == 0) {
    setSpeech("今天词都学完啦!", 2500);
    return;
  }
  qv.shownCombo = 0;
  qv.feverUntil = 0;
  prepareCurrentQuestion(now);
}

void beginFreePractice(bool wrongOnly, uint32_t now) {
  uint16_t n = engine.startFreePractice(VOCAB_COUNT, wrongOnly, wpRng);
  if (n == 0) {
    setSpeech(wrongOnly ? "暂无薄弱词!" : "暂无词库!", 2500);
    curScreen = SCR_HOME;
    return;
  }
  qv.shownCombo = 0;
  qv.feverUntil = 0;
  prepareCurrentQuestion(now);
}

void beginFlashcards() {
  engine.startFlashcardDeck(VOCAB_COUNT, wpRng);
  cardFlipped = false;
  cardFeedbackUntil = 0;
  cardFeedback[0] = '\0';
  curScreen = SCR_CARD;
}

// ---------------- Shared Room & Helper Drawing ----------------
void drawPetRoom(int topY, int bottomY, uint32_t now) {
  int grassY = bottomY - 17;
  uint16_t sky1 = isNightMode ? Col::SKY_NIGHT  : Col::SKY_DAY;
  uint16_t sky2 = isNightMode ? Col::SKY_NIGHT2 : Col::SKY_DAY2;
  uint16_t gr1  = isNightMode ? Col::GRASS_NITE : Col::GRASS_DAY;
  uint16_t gr2  = isNightMode ? Col::GRASS_NDK  : Col::GRASS_DARK;

  int midSky = (topY + grassY) / 2;
  disp.fillRect(0, topY, SCREEN_W, midSky - topY, sky1);
  disp.fillRect(0, midSky, SCREEN_W, grassY - midSky, sky2);

  if (isNightMode) {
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
    disp.fillCircle(142, topY + 10, 6, Col::YELLOW);
    int c1 = ((now / 180) % (SCREEN_W + 30)) - 20;
    int c2 = (((now / 260) + 85) % (SCREEN_W + 30)) - 20;
    disp.fillRoundRect(c1, topY + 8, 22, 6, Col::WHITE);
    disp.fillRoundRect(c1 + 4, topY + 5, 13, 4, Col::WHITE);
    disp.fillRoundRect(c2, topY + 18, 18, 5, Col::WHITE);
    disp.fillRoundRect(c2 + 4, topY + 15, 10, 4, Col::WHITE);
  }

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

void getEvolutionProgress(uint16_t& cur, uint16_t& target) {
  if (engine.pet.stage == 0)      { cur = engine.countWordsInBoxAtLeast(3); target = 30; }
  else if (engine.pet.stage == 1) { cur = engine.countWordsInBoxAtLeast(4); target = 80; }
  else if (engine.pet.stage == 2) { cur = engine.countWordsInBoxAtLeast(5); target = 150; }
  else                            { cur = engine.countWordsInBoxAtLeast(5); target = VOCAB_COUNT; }
}

// ---------------- Screen Renderers ----------------
void renderHome(uint32_t now) {
  // 1. Top HUD bar (y=0..15)
  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_BG);
  char topLeft[28];
  snprintf(topLeft, sizeof(topLeft), "D%u %s", engine.day.studyDay, getStageName(engine.pet.stage));
  disp.drawText(3, 2, topLeft, Col::YELLOW);

  // Fish coins
  drawPixelArt(disp, 86, 4, ICON_FISH, 10, 7, 1, engine.pet.stage);
  char coinBuf[10];
  snprintf(coinBuf, sizeof(coinBuf), "%u", engine.pet.fish);
  disp.drawAsciiStr(98, 5, coinBuf, Col::CYAN, 1);

  // Golden badge or Temp
  char rightBuf[12];
  if (engine.day.goldenLeft > 0) {
    snprintf(rightBuf, sizeof(rightBuf), "x2:%u", engine.day.goldenLeft);
    disp.drawAsciiStr(126, 5, rightBuf, Col::GOLD, 1);
  } else {
    snprintf(rightBuf, sizeof(rightBuf), "%dC", static_cast<int>(roundf(sensorTempC)));
    disp.drawAsciiStr(132, 5, rightBuf, Col::CREAM, 1);
  }

  // 2. Pet Room (y=16..81)
  drawPetRoom(16, 82, now);

  if (speechText[0]) {
    int tw = disp.measureUtf8(speechText);
    int bw = min(152, tw + 10);
    int bx = (SCREEN_W - bw) / 2;
    disp.fillRoundRect(bx, 18, bw, 16, Col::CREAM);
    disp.roundRect(bx, 18, bw, 16, Col::DARK_TEXT);
    disp.fillRect(78, 33, 4, 3, Col::CREAM);
    disp.drawText(bx + (bw - tw) / 2, 20, speechText, Col::DARK_TEXT);
  }

  PetMoodAnim anim = petAnim;
  if (now >= petAnimUntil) {
    if (isNightMode) anim = ANIM_SLEEP;
    else if (engine.pet.hunger < 25 || engine.pet.mood < 25) anim = ANIM_SAD;
    else anim = ANIM_IDLE;
  }
  drawPet(disp, 80, 77, engine.pet.stage, anim, now, 2);
  drawParticles();

  // 3. Stats Strip (y=82..108)
  disp.fillRect(0, 82, SCREEN_W, 27, Col::PANEL_BG);
  disp.hline(0, 82, SCREEN_W, Col::BORDER);

  disp.drawText(3, 84, "饱食", Col::ORANGE);
  drawProgressBar(29, 86, 48, 8, engine.pet.hunger, engine.pet.hunger < 25 ? Col::RED : Col::ORANGE, Col::PANEL_CARD);

  disp.drawText(82, 84, "心情", Col::PINK);
  drawProgressBar(108, 86, 49, 8, engine.pet.mood, engine.pet.mood < 25 ? Col::RED : Col::PINK, Col::PANEL_CARD);

  uint16_t evoCur = 0, evoTarget = 30;
  getEvolutionProgress(evoCur, evoTarget);
  int evoPct = min<int>(100, (evoCur * 100) / max<uint16_t>(1, evoTarget));
  disp.drawText(3, 97, "进化", Col::GREEN);
  drawProgressBar(29, 99, 78, 7, evoPct, Col::GREEN, Col::PANEL_CARD);

  char eBuf[16];
  snprintf(eBuf, sizeof(eBuf), "%u/%u", evoCur, evoTarget);
  disp.drawAsciiStr(111, 99, eBuf, Col::CREAM, 1);

  // 4. Bottom 4-Tab Bar (y=109..127)
  disp.fillRect(0, 109, SCREEN_W, 19, Col::PANEL_CARD);
  disp.hline(0, 109, SCREEN_W, Col::BORDER);
  static const char* const TABS[4] = {"远征", "闪卡", "商店", "图鉴"};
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

void renderNewIntro(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const ExpeditionItem* item = engine.currentItem();
  if (!item) return;
  const VocabWord& w = VOCAB_LIST[item->wordIdx];

  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawText(4, 2, "新词遭遇!", Col::YELLOW);
  char prog[16];
  snprintf(prog, sizeof(prog), "%u/%u", engine.itemIndex + 1, engine.itemCount);
  disp.drawAsciiStr(126, 4, prog, Col::WARM_GRAY, 1);

  disp.fillRoundRect(6, 19, 148, 86, Col::PANEL_CARD);
  disp.roundRect(6, 19, 148, 86, Col::CYAN);

  drawWordMonster(disp, 122, 24, w.en, w.posId, item->hp, item->maxHp, false, false, now, 2);
  drawMonsterHpBar(disp, 124, 46, item->hp, item->maxHp);

  disp.drawAsciiStr(12, 24, w.pos, Col::CYAN, 1);
  disp.drawAsciiFitCentered(10, 34, 108, 22, w.en, Col::WHITE, 2);

  disp.hline(14, 60, 132, Col::BORDER);
  disp.drawTextCentered(67, w.cnFull, Col::YELLOW);
  disp.drawTextCentered(86, "记住了就迎战词怪!", Col::GREEN);

  bool pulse = ((now / 400) % 2) == 0;
  disp.drawTextCentered(111, "按A迎战  B返回", pulse ? Col::YELLOW : Col::CREAM);
}

void renderQuiz(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const VocabWord& w = VOCAB_LIST[qv.wordIdx];
  bool feverActive = (qv.feverUntil > now);
  int feverPct = feverActive ? static_cast<int>((qv.feverUntil - now) * 100 / 10000)
                             : min<int>(100, qv.shownCombo * 20);

  // 1. HUD 11px (y=0..10)
  disp.fillRect(0, 0, SCREEN_W, 11, Col::PANEL_CARD);
  char hudLeft[16];
  snprintf(hudLeft, sizeof(hudLeft), "%u/%u", engine.itemIndex + 1, max<uint16_t>(1, engine.itemCount));
  disp.drawAsciiStr(3, 2, hudLeft, Col::CREAM, 1);

  drawMonsterHpBar(disp, 42, 4, qv.shownHp, qv.shownMaxHp);

  if (qv.shownCombo >= 2) {
    char cb[12];
    snprintf(cb, sizeof(cb), "x%u%s", qv.shownCombo, feverActive ? "!" : "");
    disp.drawAsciiStr(76, 2, cb, feverActive ? Col::CYAN : Col::GOLD, 1);
  }
  const char* qTag = (qv.qType == Q_EN_TO_CN) ? "EN" : (qv.qType == Q_CN_TO_EN ? "CN" : "SP");
  disp.drawAsciiStr(114, 2, qTag, Col::PURPLE, 1);
  disp.fillCircle(148, 5, 3, (engine.mode == WordPetEngine::DAILY_EXPEDITION && engine.summary.wasGolden) ? Col::GOLD : Col::GREEN);

  // 2. Prompt Zone 29px (y=11..39)
  if (feverActive) {
    juice.drawFeverBackdrop(disp, 11, 29, now);
  } else {
    disp.fillRect(0, 11, SCREEN_W, 29, Col::PANEL_BG);
  }
  disp.hline(0, 40, SCREEN_W, Col::BORDER);

  // Monster on right side (x=134, y=13)
  drawWordMonster(disp, 134, 14, w.en, w.posId, qv.shownHp, qv.shownMaxHp,
                  qv.monsterHurt, qv.monsterTamed, now, 2);

  if (qv.qType == Q_EN_TO_CN) {
    disp.drawAsciiFitCentered(2, 13, 128, 25, qv.promptText, Col::WHITE, 2);
  } else if (qv.qType == Q_CN_TO_EN) {
    disp.drawTextWrapped2Lines(2, 12, 128, 27, qv.promptText, Col::YELLOW);
  } else {
    // Fill blank: word with '_' + small CN hint underneath
    disp.drawAsciiFitCentered(2, 12, 128, 16, qv.promptText, Col::WHITE, 2);
    disp.drawText(6, 27, w.cnShort, Col::CYAN);
  }

  // 3. Answer Zone (y=41..111)
  if (!qv.fallbackList) {
    static constexpr int SX[4] = {2, 81, 2, 2};
    static constexpr int SY[4] = {41, 61, 93, 61};
    static constexpr int SW[4] = {156, 77, 156, 77};
    static constexpr int SH[4] = {18, 30, 18, 30};

    for (uint8_t slot = 0; slot < 4; ++slot) {
      uint16_t bg = Col::PANEL_CARD;
      uint16_t bd = Col::BORDER;
      uint16_t fg = Col::CREAM;
      bool flashWhite = false;

      if (qv.answered) {
        if (slot == qv.correctSlot) {
          bg = Col::DARK_GREEN; bd = Col::GREEN; fg = Col::WHITE;
          if (qv.wasCorrect && juice.isHitstop(now)) flashWhite = true;
        } else if (!qv.wasCorrect && !qv.wasDontKnow && slot == qv.chosenSlot) {
          bg = Col::DARK_RED; bd = Col::RED; fg = Col::WHITE;
        }
      }

      juice.drawCrossCard(disp, slot, SX[slot], SY[slot], SW[slot], SH[slot], bg, bd, flashWhite);
      const char* txt = qv.optText[qv.slotToOpt[slot]];
      if (qv.qType == Q_FILL_BLANK) {
        disp.drawAsciiFitCentered(SX[slot] + 3, SY[slot] + 1, SW[slot] - 6, SH[slot] - 2, txt, fg, 2);
      } else if (qv.qType == Q_CN_TO_EN) {
        disp.drawAsciiFitCentered(SX[slot] + 4, SY[slot] + 1, SW[slot] - 8, SH[slot] - 2, txt, fg, 1);
      } else {
        disp.drawTextWrapped2Lines(SX[slot] + 4, SY[slot] + 1, SW[slot] - 8, SH[slot] - 2, txt, fg);
      }
    }
  } else {
    // Fallback 4-row full-width list for ultra-long custom words
    for (int i = 0; i < 4; ++i) {
      int ry = 43 + i * 17;
      uint16_t bg = Col::PANEL_CARD;
      uint16_t bd = Col::BORDER;
      uint16_t fg = Col::CREAM;
      if (qv.answered) {
        if (i == qv.correctSlot) { bg = Col::DARK_GREEN; bd = Col::GREEN; fg = Col::WHITE; }
        else if (!qv.wasCorrect && !qv.wasDontKnow && i == qv.chosenSlot) { bg = Col::DARK_RED; bd = Col::RED; fg = Col::WHITE; }
      } else if (i == qv.listCursor) {
        bg = Col::PANEL_SEL; bd = Col::YELLOW; fg = Col::YELLOW;
      }
      disp.fillRoundRect(4, ry, 152, 15, bg);
      disp.roundRect(4, ry, 152, 15, bd);
      const char* txt = qv.optText[qv.slotToOpt[i]];
      disp.drawText(10, ry + 2, txt, fg);
    }
  }

  // 4. Bottom Bar 15px (y=113..127) with mini kitty catching fish + Fever bar
  juice.drawQuizBottomBar(disp, engine.pet.stage, now, feverActive, feverPct, qv.statusMsg, qv.statusCol);

  // 5. Flying fish & floating +N FX on top
  juice.drawQuizFx(disp, now);
}

void renderSummary(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const ExpeditionSummary& s = engine.summary;

  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
  disp.drawTextCentered(2, s.wasGolden ? "黄金远征胜利!" : "远征胜利!", Col::YELLOW);

  drawPet(disp, 32, 64, engine.pet.stage, ANIM_HAPPY, now, 2);

  char l1[32], l2[32], l3[32], l4[32];
  snprintf(l1, sizeof(l1), "答对: %u/%u", s.correct, s.answered);
  snprintf(l2, sizeof(l2), "升级词: +%u", s.promoted);
  snprintf(l3, sizeof(l3), "新学词: +%u", s.newLearned);
  snprintf(l4, sizeof(l4), "鱼干+%u 怪:%u", s.fishEarned, s.monstersDefeated);

  disp.drawText(64, 22, l1, Col::GREEN);
  disp.drawText(64, 37, l2, Col::CYAN);
  disp.drawText(64, 52, l3, Col::YELLOW);
  disp.drawText(64, 67, l4, Col::ORANGE);

  disp.fillRoundRect(6, 86, 148, 22, Col::PANEL_CARD);
  disp.roundRect(6, 86, 148, 22, Col::BORDER);
  char nextMsg[40];
  snprintf(nextMsg, sizeof(nextMsg), "明日待复习: %u词", engine.countDueWords());
  disp.drawTextCentered(91, nextMsg, Col::CREAM);

  disp.drawTextCentered(113, "按A返回主页", Col::YELLOW);
}

void renderCard(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const ExpeditionItem* item = engine.currentItem();
  if (!item) return;
  const VocabWord& w = VOCAB_LIST[item->wordIdx];
  const WordState& ws = engine.words[item->wordIdx];

  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawText(4, 2, "闪卡预习", Col::PURPLE);
  char boxBuf[16];
  snprintf(boxBuf, sizeof(boxBuf), "Box %u", ws.box);
  disp.drawAsciiStr(120, 4, boxBuf, Col::CYAN, 1);

  disp.fillRoundRect(8, 19, 144, 86, Col::PANEL_CARD);
  disp.roundRect(8, 19, 144, 86, cardFlipped ? Col::YELLOW : Col::PURPLE);

  disp.drawAsciiStr(14, 24, w.pos, Col::CYAN, 1);
  disp.drawAsciiFitCentered(12, 34, 136, 22, w.en, Col::WHITE, 2);
  disp.hline(18, 60, 124, Col::BORDER);

  if (!cardFlipped) {
    bool pulse = ((now / 450) % 2) == 0;
    disp.drawTextCentered(74, "按A翻开释义", pulse ? Col::YELLOW : Col::WARM_GRAY);
  } else {
    disp.drawTextCentered(68, w.cnFull, Col::YELLOW);
    if (now < cardFeedbackUntil && cardFeedback[0]) {
      disp.drawTextCentered(86, cardFeedback, Col::GREEN);
    } else {
      disp.drawTextCentered(86, "A排入待考  右下一词", Col::CYAN);
    }
  }

  disp.drawTextCentered(112, cardFlipped ? "A待考 右跳过 B返" : "A翻卡 上下换词 B返", Col::WARM_GRAY);
}

void renderShop(uint32_t now) {
  drawPetRoom(0, 63, now);

  disp.fillRoundRect(4, 4, 54, 13, Col::PANEL_BG);
  drawPixelArt(disp, 8, 7, ICON_FISH, 10, 7, 1, 1);
  char cBuf[12];
  snprintf(cBuf, sizeof(cBuf), "x%u", engine.pet.fish);
  disp.drawAsciiStr(21, 7, cBuf, Col::YELLOW, 1);

  if (speechText[0] && now < speechUntil) {
    int tw = disp.measureUtf8(speechText);
    int bw = min(96, tw + 8);
    disp.fillRoundRect(SCREEN_W - bw - 4, 4, bw, 15, Col::CREAM);
    disp.drawText(SCREEN_W - bw, 6, speechText, Col::DARK_TEXT);
  }

  PetMoodAnim anim = (now < petAnimUntil) ? petAnim : (isNightMode ? ANIM_SLEEP : ANIM_IDLE);
  drawPet(disp, 80, 60, engine.pet.stage, anim, now, 2);
  drawParticles();

  disp.fillRect(0, 63, SCREEN_W, 65, Col::PANEL_BG);
  disp.hline(0, 63, SCREEN_W, Col::BORDER);

  static const char* const NAMES[4] = {"摸摸头", "小鱼干", "热牛奶", "豪华蛋糕"};
  static const char* const DESCS[4] = {"免费 +心情", "2鱼 +25饱食", "5鱼 +45饱+15心", "10鱼 全满+25经验"};

  // Show 3 visible items sliding window
  int startIdx = (shopIdx >= 3) ? 1 : 0;
  for (int row = 0; row < 3; ++row) {
    int i = startIdx + row;
    int ry = 67 + row * 18;
    bool sel = (i == shopIdx);
    disp.fillRoundRect(4, ry, 152, 16, sel ? Col::PANEL_SEL : Col::PANEL_CARD);
    disp.roundRect(4, ry, 152, 16, sel ? Col::YELLOW : Col::BORDER);
    disp.drawText(8, ry + 2, NAMES[i], sel ? Col::YELLOW : Col::WHITE);
    int dw = disp.measureUtf8(DESCS[i]);
    disp.drawText(152 - dw, ry + 2, DESCS[i], sel ? Col::CYAN : Col::WARM_GRAY);
  }
  disp.drawAsciiStr(124, 121, "B:Back", Col::WARM_GRAY, 1);
}

void renderStats(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawText(4, 2, statsPage == 0 ? "成长与词盒" : "设置与练习", Col::YELLOW);
  disp.drawAsciiStr(114, 4, statsPage == 0 ? "1/2 >" : "< 2/2", Col::CYAN, 1);

  if (statsPage == 0) {
    disp.fillRoundRect(4, 18, 152, 52, Col::PANEL_CARD);
    disp.roundRect(4, 18, 152, 52, Col::BORDER);

    char l1[40], l2[40], l3[40];
    snprintf(l1, sizeof(l1), "学习日:%u 待复习:%u", engine.day.totalDays, engine.countDueWords());
    snprintf(l2, sizeof(l2), "答对:%lu 最高连击:%u", (unsigned long)engine.stat.correct, engine.stat.bestCombo);
    snprintf(l3, sizeof(l3), "词怪:%u 室温:%.0fC", engine.stat.monstersDefeated, sensorTempC);
    disp.drawText(8, 21, l1, Col::GREEN);
    disp.drawText(8, 36, l2, Col::CYAN);
    disp.drawText(8, 51, l3, Col::CREAM);

    // 8-box mini distribution chart (Box 0..7)
    disp.fillRoundRect(4, 73, 152, 41, Col::PANEL_CARD);
    disp.roundRect(4, 73, 152, 41, Col::BORDER);
    uint16_t bCnt[8]{};
    for (uint16_t i = 0; i < VOCAB_COUNT; ++i) bCnt[engine.words[i].box & 7]++;
    for (int b = 0; b < 8; ++b) {
      int bx = 11 + b * 18;
      int barH = min<int>(22, (bCnt[b] * 22 + 29) / max<int>(1, (b == 0 ? 300 : 80)));
      if (bCnt[b] > 0 && barH < 2) barH = 2;
      uint16_t col = (b == 0) ? Col::WARM_GRAY : (b <= 2 ? Col::ORANGE : (b <= 4 ? Col::CYAN : Col::GREEN));
      disp.fillRect(bx, 101 - barH, 10, barH, col);
      char num[4];
      snprintf(num, sizeof(num), "%d", b);
      disp.drawAsciiStr(bx + 2, 104, num, Col::CREAM, 1);
    }
    disp.drawTextCentered(115, "左右翻页  B返回", Col::WARM_GRAY);
  } else {
    const char* items[6] = {
      "自由练习(全词库)",
      "薄弱词强化练习",
      engine.cfg.sound ? "游戏音效: 开" : "游戏音效: 关",
      "进入星空屏保",
      "进化演示预览",
      "长按A清空存档"
    };
    int startIdx = max(0, min(settingsIdx - 1, 2));
    for (int r = 0; r < 4; ++r) {
      int i = startIdx + r;
      int ry = 20 + r * 22;
      bool sel = (i == settingsIdx);
      disp.fillRoundRect(4, ry, 152, 18, sel ? Col::PANEL_SEL : Col::PANEL_CARD);
      disp.roundRect(4, ry, 152, 18, sel ? Col::YELLOW : Col::BORDER);
      uint16_t fg = (i == 5 && sel) ? Col::RED : (sel ? Col::YELLOW : Col::CREAM);
      disp.drawText(10, ry + 3, items[i], fg);

      if (i == 5 && sel && input.isDown(BTN_A)) {
        uint32_t held = input.heldMs(BTN_A, now);
        int pct = min<int>(100, static_cast<int>((held * 100) / 1500));
        drawProgressBar(98, ry + 5, 52, 8, pct, Col::RED, Col::PANEL_BG);
      }
    }
    disp.drawTextCentered(113, "上下选 A执行 左右翻", Col::WARM_GRAY);
  }
}

void renderEvolve(uint32_t now) {
  disp.clear(Col::SKY_NIGHT);
  for (int i = 0; i < 12; ++i) {
    int sx = (i * 37 + (now / 40)) % (SCREEN_W - 8);
    int sy = (i * 23 + (i % 3) * 15) % (SCREEN_H - 20);
    if (((now / 150) + i) % 2 == 0) {
      drawPixelArt(disp, sx, sy, ICON_STAR, 7, 7, 1, 3);
    }
  }

  disp.drawTextCentered(8, "恭喜!宠物进化啦!", Col::YELLOW);
  bool flashOld = ((now - evolveStartMs) < 1200) && (((now / 120) % 2) == 0);
  drawPet(disp, 80, 82, flashOld ? evolveFromStage : evolveToStage, ANIM_HAPPY, now, 2);

  char msg[36];
  snprintf(msg, sizeof(msg), "新形态: %s", getStageName(evolveToStage));
  disp.drawTextCentered(90, msg, Col::CYAN);
  if (now - evolveStartMs > 1200) {
    disp.drawTextCentered(110, "按A继续冒险", Col::CREAM);
  }
}

// ---------------- Logic Handlers ----------------
void enterScreensaver(uint32_t now) {
  curScreen = SCR_SCREENSAVER;
  if (!screensaverLowFreq) {
    setCpuFrequencyMhz(80);
    screensaverLowFreq = true;
  }
  juice.drawScreensaver(disp, engine.pet.stage, now);
  disp.show();
}

void exitScreensaver() {
  if (screensaverLowFreq) {
    setCpuFrequencyMhz(240);
    screensaverLowFreq = false;
  }
  curScreen = SCR_HOME;
  sfx.playMove();
}

void handleHome(uint32_t now) {
  if (input.justPressed(BTN_LEFT))  { homeTab = (homeTab + 3) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_RIGHT)) { homeTab = (homeTab + 1) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_B)) {
    // B on Home opens Settings directly (no accidental mute!)
    sfx.playSelect();
    statsPage = 1;
    settingsIdx = 0;
    curScreen = SCR_STATS;
    return;
  }
  if (input.justPressed(BTN_A)) {
    sfx.playSelect();
    if (homeTab == 0) beginDailyExpedition(now);
    else if (homeTab == 1) beginFlashcards();
    else if (homeTab == 2) { curScreen = SCR_SHOP; shopIdx = 0; }
    else { curScreen = SCR_STATS; statsPage = 0; settingsIdx = 0; }
    return;
  }

  // Auto enter near-black starry screensaver after idle timeout (no SLPIN!)
  if (now - input.lastAnyInputMs >= SCREENSAVER_IDLE_MS) {
    enterScreensaver(now);
    return;
  }

  if (now > speechUntil && now - lastBubbleMs > 5000) {
    lastBubbleMs = now;
    uint16_t due = engine.countDueWords();
    if (engine.pet.hunger < 30) {
      setSpeech("肚子饿了,快去远征!", 4000);
    } else if (isNightMode) {
      setSpeech("天黑啦,晚安喵~", 4000);
    } else if (due > 0) {
      char buf[40];
      snprintf(buf, sizeof(buf), "有%u个词待复习!", due);
      setSpeech(buf, 4000);
    } else if (engine.day.goldenLeft > 0) {
      setSpeech("黄金远征双倍鱼干!", 4000);
    } else if (sensorTempC > 29.0f) {
      setSpeech("好暖和喵~", 3500);
    } else if (sensorTempC < 16.0f) {
      setSpeech("有点凉喵~", 3500);
    } else {
      static const char* const QUOTES[] = {
        "一起远征背词吧!", "今天也要加油喵!", "想吃小鱼干~", "元气满满喵!"
      };
      setSpeech(QUOTES[esp_random() % 4], 3500);
    }
  }
}

void handleNewIntro(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    engine.cancelExpedition();
    storage.flush(engine, vocabPackCrc, now, true);
    curScreen = SCR_HOME;
    return;
  }
  if (input.justPressed(BTN_A)) {
    sfx.playSelect();
    engine.markIntroSeen();
    prepareCurrentQuestion(now);
  }
}

void applyQuizChoice(uint8_t slot, bool isDontKnow, uint32_t now) {
  qv.answered = true;
  qv.wasDontKnow = isDontKnow;
  qv.chosenSlot = slot;
  qv.answeredAt = now;

  bool correct = (!isDontKnow) && (slot == qv.correctSlot);
  AnswerOutcome out = engine.submitAnswer(correct, isDontKnow);
  qv.wasCorrect = out.correct;
  qv.shownCombo = out.combo;

  if (out.feverTriggered) {
    qv.feverUntil = now + 10000;
  }

  static constexpr int SLOT_CX[4] = {80, 119, 80, 40};
  static constexpr int SLOT_CY[4] = {50, 76, 102, 76};

  if (out.correct) {
    qv.monsterHurt = true;
    if (qv.shownHp > 0) qv.shownHp--;
    qv.monsterTamed = out.monsterDefeated;

    // Answering words feeds and cheers up the pet!
    engine.pet.hunger = min<int>(100, engine.pet.hunger + (out.monsterDefeated ? 8 : 3));
    engine.pet.mood   = min<int>(100, engine.pet.mood + 4);

    bool feverNow = (qv.feverUntil > now);
    int popVal = out.fishGained > 0 ? out.fishGained : (out.expGained > 0 ? out.expGained : 1);
    juice.triggerHit(SLOT_CX[slot], SLOT_CY[slot], popVal, out.combo, feverNow, now);

    if (out.monsterDefeated) {
      sfx.playMonsterDefeat();
      if (out.fishGained > 0) snprintf(qv.statusMsg, sizeof(qv.statusMsg), "驯服词怪! +%u鱼", out.fishGained);
      else snprintf(qv.statusMsg, sizeof(qv.statusMsg), "驯服词怪!");
    } else {
      sfx.playComboStep(out.combo);
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "命中! 怪血:%u", qv.shownHp);
    }
    qv.statusCol = Col::GREEN;

    if (out.evolved) {
      evolveFromStage = out.prevStage;
      evolveToStage = out.newStage;
      evolveReturnScreen = engine.expeditionFinished ? SCR_SUMMARY : SCR_QUIZ;
      evolveStartMs = now;
      curScreen = SCR_EVOLVE;
      sfx.playEvolve();
    }
  } else {
    qv.feverUntil = 0;
    if (isDontKnow) {
      sfx.playDontKnow();
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "记住绿框再战!");
      qv.statusCol = Col::CYAN;
    } else {
      juice.triggerMiss(now);
      if (out.comboBroken) sfx.playComboBreak();
      else sfx.playWrong();
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "答错了 再记一遍");
      qv.statusCol = Col::RED;
    }
  }

  storage.markDirty();
  storage.flush(engine, vocabPackCrc, now, engine.expeditionFinished);
}

void handleQuiz(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    engine.cancelExpedition();
    storage.flush(engine, vocabPackCrc, now, true);
    curScreen = SCR_HOME;
    return;
  }

  if (qv.answered) {
    uint32_t waitMs = qv.wasCorrect ? 650 : 1250;
    if ((now - qv.answeredAt >= waitMs) || input.justPressed(BTN_A)) {
      if (engine.expeditionFinished) {
        if (engine.mode == WordPetEngine::IDLE) {
          sfx.playChest();
          storage.flush(engine, vocabPackCrc, now, true);
          curScreen = SCR_SUMMARY;
        }
      } else {
        prepareCurrentQuestion(now);
      }
    }
    return;
  }

  if (!qv.fallbackList) {
    // A = "不会" (non-punishing reveal!)
    if (input.justPressed(BTN_A)) {
      applyQuizChoice(qv.correctSlot, true, now);
      return;
    }
    bool wobble = false;
    int8_t dirSlot = input.pollCrossSubmit(now, wobble);
    if (wobble) {
      juice.triggerWobble(now);
      sfx.playWobble();
      strncpy(qv.statusMsg, "单按一个方向哦", sizeof(qv.statusMsg) - 1);
      qv.statusCol = Col::ORANGE;
    } else if (dirSlot >= 0 && dirSlot < 4) {
      applyQuizChoice(static_cast<uint8_t>(dirSlot), false, now);
    }
  } else {
    if (input.justPressed(BTN_UP))   { qv.listCursor = (qv.listCursor + 3) % 4; sfx.playMove(); }
    if (input.justPressed(BTN_DOWN)) { qv.listCursor = (qv.listCursor + 1) % 4; sfx.playMove(); }
    if (input.justPressed(BTN_A))    { applyQuizChoice(static_cast<uint8_t>(qv.listCursor), false, now); }
  }
}

void handleSummary(uint32_t now) {
  if (input.justPressed(BTN_A) || input.justPressed(BTN_B)) {
    sfx.playSelect();
    setPetAnim(ANIM_HAPPY, 2500);
    setSpeech("远征辛苦啦喵!", 3000);
    curScreen = SCR_HOME;
  }
}

void handleCard(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    engine.cancelExpedition();
    storage.flush(engine, vocabPackCrc, now, true);
    curScreen = SCR_HOME;
    return;
  }

  const ExpeditionItem* item = engine.currentItem();
  if (!item) { curScreen = SCR_HOME; return; }

  if (!cardFlipped) {
    if (input.justPressed(BTN_A)) {
      cardFlipped = true;
      sfx.playSelect();
    } else if (input.justPressed(BTN_UP) || input.justPressed(BTN_DOWN) || input.justPressed(BTN_RIGHT)) {
      sfx.playMove();
      engine.advanceFlashcard();
      if (!engine.currentItem()) engine.startFlashcardDeck(VOCAB_COUNT, wpRng);
      cardFlipped = false;
    }
  } else {
    if (input.justPressed(BTN_A) || input.justPressed(BTN_LEFT)) {
      // Queue for quiz ONLY — never inflates Box!
      engine.markFlashcardKnown(item->wordIdx);
      storage.markDirty();
      sfx.playCorrect();
      engine.advanceFlashcard();
      if (!engine.currentItem()) engine.startFlashcardDeck(VOCAB_COUNT, wpRng);
      cardFlipped = false;
    } else if (input.justPressed(BTN_RIGHT) || input.justPressed(BTN_DOWN)) {
      sfx.playMove();
      engine.advanceFlashcard();
      if (!engine.currentItem()) engine.startFlashcardDeck(VOCAB_COUNT, wpRng);
      cardFlipped = false;
    }
  }
}

void handleShop(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    storage.flush(engine, vocabPackCrc, now, true);
    curScreen = SCR_HOME;
    return;
  }
  if (input.justPressed(BTN_UP))   { shopIdx = (shopIdx + 3) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { shopIdx = (shopIdx + 1) % 4; sfx.playMove(); }

  if (input.justPressed(BTN_A)) {
    if (shopIdx == 0) {
      if (now - lastPetHeadMs >= 8000) {
        lastPetHeadMs = now;
        engine.pet.mood = min<int>(100, engine.pet.mood + 8);
        storage.markDirty();
      }
      sfx.playPurr();
      setPetAnim(ANIM_HAPPY, 1800);
      setSpeech("呼噜呼噜~", 2000);
      for (int i = 0; i < 3; ++i) spawnParticle(80, 38, 0);
    } else if (shopIdx == 1) {
      if (engine.pet.fish >= 2) {
        engine.pet.fish -= 2;
        engine.pet.hunger = min<int>(100, engine.pet.hunger + 25);
        engine.pet.mood   = min<int>(100, engine.pet.mood + 5);
        sfx.playEat();
        setPetAnim(ANIM_EAT, 2000);
        setSpeech("好吃喵!", 2200);
        for (int i = 0; i < 3; ++i) spawnParticle(80, 40, 2);
        storage.markDirty();
      } else {
        sfx.playWrong();
        setSpeech("鱼干不足,去远征!", 2200);
      }
    } else if (shopIdx == 2) {
      if (engine.pet.fish >= 5) {
        engine.pet.fish -= 5;
        engine.pet.hunger = min<int>(100, engine.pet.hunger + 45);
        engine.pet.mood   = min<int>(100, engine.pet.mood + 15);
        sfx.playEat();
        setPetAnim(ANIM_EAT, 2200);
        setSpeech("暖暖热牛奶!", 2200);
        for (int i = 0; i < 3; ++i) spawnParticle(80, 38, 0);
        storage.markDirty();
      } else {
        sfx.playWrong();
        setSpeech("鱼干不足,去远征!", 2200);
      }
    } else if (shopIdx == 3) {
      if (engine.pet.fish >= 10) {
        engine.pet.fish -= 10;
        engine.pet.hunger = 100;
        engine.pet.mood   = 100;
        engine.pet.exp    += 25;
        sfx.playChest();
        setPetAnim(ANIM_HAPPY, 2400);
        setSpeech("豪华大餐喵!", 2400);
        for (int i = 0; i < 4; ++i) spawnParticle(80, 36, 1);
        storage.markDirty();
      } else {
        sfx.playWrong();
        setSpeech("鱼干不足,去远征!", 2200);
      }
    }
  }
}

void handleStats(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    storage.flush(engine, vocabPackCrc, now, true);
    curScreen = SCR_HOME;
    return;
  }
  if (input.justPressed(BTN_LEFT) || input.justPressed(BTN_RIGHT)) {
    statsPage = 1 - statsPage;
    sfx.playMove();
    return;
  }
  if (statsPage != 1) return;

  if (input.justPressed(BTN_UP))   { settingsIdx = (settingsIdx + 5) % 6; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { settingsIdx = (settingsIdx + 1) % 6; sfx.playMove(); }

  if (input.justPressed(BTN_A)) {
    if (settingsIdx == 0) {
      sfx.playSelect();
      beginFreePractice(false, now);
    } else if (settingsIdx == 1) {
      sfx.playSelect();
      beginFreePractice(true, now);
    } else if (settingsIdx == 2) {
      engine.cfg.sound = engine.cfg.sound ? 0 : 1;
      sfx.enabled = (engine.cfg.sound != 0);
      if (sfx.enabled) sfx.playSelect();
      storage.markDirty();
    } else if (settingsIdx == 3) {
      enterScreensaver(now);
    } else if (settingsIdx == 4) {
      // Dev preview of evolution screen without altering saved stage
      evolveFromStage = engine.pet.stage;
      evolveToStage = static_cast<uint8_t>((engine.pet.stage + 1) % 4);
      evolveReturnScreen = SCR_STATS;
      evolveStartMs = now;
      curScreen = SCR_EVOLVE;
      sfx.playEvolve();
    }
  }

  if (settingsIdx == 5 && input.isDown(BTN_A) && input.heldMs(BTN_A, now) >= 1500) {
    engine.reset(VOCAB_COUNT);
    sfx.enabled = true;
    storage.flush(engine, vocabPackCrc, now, true);
    sfx.playBack();
    setSpeech("已重置存档!", 2500);
    curScreen = SCR_HOME;
  }
}

void handleEvolve(uint32_t now) {
  if ((now - evolveStartMs > 1200) && (input.justPressed(BTN_A) || input.justPressed(BTN_B))) {
    sfx.playSelect();
    if (evolveReturnScreen == SCR_QUIZ) {
      prepareCurrentQuestion(now);
    } else {
      curScreen = evolveReturnScreen;
    }
  }
}

void handleScreensaver(uint32_t now) {
  for (uint8_t b = 0; b < BTN_COUNT; ++b) {
    if (input.justPressed(b)) {
      exitScreensaver();
      return;
    }
  }
  if (juice.screensaverFrameDue(now)) {
    juice.drawScreensaver(disp, engine.pet.stage, now);
    disp.show();
  }
}

// ---------------- Main Setup & Loop ----------------
void setup() {
  Serial.begin(115200);
  delay(80);
  Serial.println("\n[WordPet v2.0] Booting Xueersi XiaoMiao ESP32...");

  vocabPackCrc = computePackCrc();
  input.begin(millis());
  initSensors();
  sfx.begin();
  disp.begin();

  bool loaded = storage.load(engine, VOCAB_COUNT, vocabPackCrc, millis());
  if (!loaded) {
    engine.reset(VOCAB_COUNT);
    storage.flush(engine, vocabPackCrc, millis(), true);
  }
  bool advancedDay = engine.onColdBoot();
  if (advancedDay) {
    storage.flush(engine, vocabPackCrc, millis(), true);
    char msg[40];
    snprintf(msg, sizeof(msg), "第%u天! 黄金远征x2", engine.day.studyDay);
    setSpeech(msg, 4500);
  }
  sfx.enabled = (engine.cfg.sound != 0);

  // Welcome Splash
  disp.clear(Col::PANEL_BG);
  drawPet(disp, 80, 66, engine.pet.stage, ANIM_HAPPY, millis(), 2);
  disp.drawTextCentered(74, "词宠 WordPet v2", Col::YELLOW);
  disp.drawTextCentered(94, "600词 7盒记忆远征", Col::CYAN);
  disp.show();
  sfx.playBoot();

  uint32_t t0 = millis();
  while (millis() - t0 < 1000) {
    sfx.update();
    delay(10);
  }
  lastUptimeTickMs = millis();

  Serial.printf("[WordPet v2.0] Ready! Day:%u Stage:%u Fish:%u Due:%u Box3+:%u/%u\n",
                engine.day.studyDay, engine.pet.stage, engine.pet.fish,
                engine.countDueWords(), engine.countWordsInBoxAtLeast(3), VOCAB_COUNT);
}

void loop() {
  uint32_t now = millis();
  input.update(now);
  sfx.update();

  if (curScreen == SCR_SCREENSAVER) {
    handleScreensaver(now);
    delay(40); // low power 5fps screensaver at 80MHz
    return;
  }

  updateSensors(now);
  updateParticles(now);
  juice.update(now, disp);

  // Tick uptime every 60s (advances study day after 16h for USB desk-pet mode)
  if (now - lastUptimeTickMs >= 60000) {
    lastUptimeTickMs += 60000;
    if (engine.tickUptime(60)) {
      storage.flush(engine, vocabPackCrc, now, true);
    }
  }

  // Periodic batched flush (no-op unless dirty >= 10 or dirty > 0 for 60s)
  storage.flush(engine, vocabPackCrc, now, false);

  switch (curScreen) {
    case SCR_HOME:      handleHome(now);      renderHome(now);      break;
    case SCR_NEW_INTRO: handleNewIntro(now);  renderNewIntro(now);  break;
    case SCR_QUIZ:      handleQuiz(now);      renderQuiz(now);      break;
    case SCR_SUMMARY:   handleSummary(now);   renderSummary(now);   break;
    case SCR_CARD:      handleCard(now);      renderCard(now);      break;
    case SCR_SHOP:      handleShop(now);      renderShop(now);      break;
    case SCR_STATS:     handleStats(now);     renderStats(now);     break;
    case SCR_EVOLVE:    handleEvolve(now);    renderEvolve(now);    break;
    default: break;
  }

  disp.setOffset(0, 0);
  disp.show();
  delay(22); // ~35 FPS crisp animation
}
