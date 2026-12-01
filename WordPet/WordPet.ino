#include <Arduino.h>
#include <esp_system.h>
#include <math.h>
#include <memory>
#include <new>
#include <string.h>

#include "vocab_data.h"
#include "vocab_pack.h"
#include "display_st7735.h"
#include "sound.h"
#include "sprites.h"
#include "sprites_v3.h"
#include "monsters.h"
#include "juice.h"
#include "input_v2.h"
#include "wordpet_engine.h"
#include "storage_v2.h"
#include "gameplay_v3.h"
#include "backup_v3.h"
#include "companion_proto.h"
#include "wifi_portal.h"
#include "espnow_multi.h"

// Double Arduino loopTask stack from 8KB to 16KB to keep LittleFS/NVS/WiFi/WebServer headroom safe.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// ---------------- Hardware Sensors (Xueersi XiaoMiao ESP32) ----------------
constexpr int PIN_LIGHT_ADC = 36;
constexpr int PIN_TEMP_ADC  = 39;

static int      sensorLight  = 2000;
static int      sensorTempAdc = 0;
static float    sensorTempC  = 24.0f;
static bool     isNightMode  = false;
static uint32_t lastSensorMs = 0;
static uint16_t sensorLightMv = 0, sensorTempMv = 0;
static uint16_t lightCalBright = 0;
static uint8_t  lightCalStep = 0;
static bool     epochSyncedThisBoot = false;
static GameplayV3 gp3;

uint32_t currentEpoch(uint32_t nowMs);
int16_t currentTimezone();

void initSensors() {
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
}

void updateSensors(uint32_t now, bool fastLight, bool diagnostics) {
  const uint32_t interval = fastLight ? 50 : 800;
  if (now - lastSensorMs < interval) return;
  lastSensorMs = now;

  int lSum = 0;
  for (int i = 0; i < 4; ++i) lSum += analogRead(PIN_LIGHT_ADC);
  sensorLight = lSum / 4;

  if (!fastLight) {
    if (epochSyncedThisBoot) {
      const int32_t localMinutes = static_cast<int32_t>(currentEpoch(now) / 60) + currentTimezone();
      const int minute = (localMinutes % 1440 + 1440) % 1440;
      isNightMode = minute >= 22 * 60 || minute < 6 * 60;
    } else {
      const int darkness = gp3.normalizedLightDarkness(sensorLight);
      if (darkness < 0 || darkness <= 550) isNightMode = false;
      else if (darkness >= 750) isNightMode = true;
    }

    int tSum = 0;
    for (int i = 0; i < 4; ++i) tSum += analogRead(PIN_TEMP_ADC);
    sensorTempAdc = tSum / 4;
    if (diagnostics) {
      sensorLightMv = analogReadMilliVolts(PIN_LIGHT_ADC);
      sensorTempMv = analogReadMilliVolts(PIN_TEMP_ADC);
    }
    if (sensorTempAdc > 50 && sensorTempAdc < 4045) {
      float v = sensorTempAdc * (3.3f / 4095.0f);
      float r = 10000.0f * v / (3.3f - v);
      float temp = 1.0f / (logf(r / 10000.0f) / 3950.0f + 1.0f / 298.15f) - 273.15f;
      if (temp > -20.0f && temp < 80.0f) {
        sensorTempC = sensorTempC * 0.7f + temp * 0.3f;
      }
    }
  }
}

// ---------------- Core Subsystems ----------------
static DisplayST7735  disp;
static SoundEngine    sfx;
static InputV2        input;
static JuiceEngine    juice;
static VocabProvider  vocab;
alignas(WordPetEngine) static uint8_t engineMem[sizeof(WordPetEngine)];
static WordPetEngine& engine = *reinterpret_cast<WordPetEngine*>(engineMem);
// Storage snapshot defaults are also constructed in RAM instead of copied from flash.
alignas(StorageV2) static uint8_t storageMem[sizeof(StorageV2)];
static StorageV2& storage = *reinterpret_cast<StorageV2*>(storageMem);
static DayLogRing     dayLog;
static CompanionProto companion;
static WifiPortal     wifiPortal;
alignas(EspNowMulti) static uint8_t multiMem[sizeof(EspNowMulti)];
static EspNowMulti& multi = *reinterpret_cast<EspNowMulti*>(multiMem);

static uint32_t wpRng() { return esp_random(); }

// Simple deterministic PRNG for ESP-NOW synchronized duels
static uint32_t duelPrngState = 1;
static uint32_t duelRng() {
  duelPrngState = duelPrngState * 1664525u + 1013904223u;
  return duelPrngState;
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
  SCR_SCREENSAVER,
  SCR_RESCUE,
  SCR_BOSS,
  SCR_TRUEFALSE,
  SCR_SYLLABLE,
  SCR_WIFI,
  SCR_MULTI,
  SCR_SENSOR_CAL
};
static constexpr int MENU_CNT = 13;

static ScreenId curScreen        = SCR_HOME;
static int      homeTab          = 0; // 0=远征/救援, 1=闪卡, 2=商店, 3=图鉴
static int      shopTab          = 0; // 0=零食, 1=房间装扮
static int      shopIdx          = 0;
static int      statsPage        = 0; // 0=成长词盒, 1=词怪图鉴, 2=玩法与联机
static int      codexCursor      = 0;
static int      menuIdx          = 0;

static PetMoodAnim petAnim       = ANIM_IDLE;
static uint32_t    petAnimUntil  = 0;
static uint32_t    lastPetHeadMs = 0;
static uint32_t    lastBubbleMs  = 0;
static uint32_t    lastUptimeTickMs = 0;
static char        speechText[48] = "出发每日远征吧!";
static uint32_t    speechUntil    = 0;
static bool        gp3Dirty       = false;
static bool        v35Dirty       = false;
static uint32_t    saveRetryAfterMs = 0;
static uint32_t    syncBootMillis = 0;

// Visiting friend kitty overlay on Home
static bool     friendActive = false;
static uint8_t  friendStage = 1, friendBranch = 0;
static uint32_t friendUntilMs = 0;

static constexpr uint32_t SCREENSAVER_IDLE_MS = 90000;

uint32_t currentEpoch(uint32_t nowMs) {
  if (!epochSyncedThisBoot) return 0;
  return engine.day.lastSyncEpoch + (nowMs - syncBootMillis) / 1000u;
}

int16_t currentTimezone() { return engine.day.tzMin; }

void updateActiveSlotBoxes() {
  const uint8_t slot = vocab.activePackId;
  const uint16_t box2 = engine.countWordsInBoxAtLeast(2);
  const uint16_t box4 = engine.countWordsInBoxAtLeast(4);
  const uint16_t box5 = engine.countWordsInBoxAtLeast(5);
  v35Dirty |= gp3.v35.slotBox2[slot] != box2 || gp3.v35.slotBox4[slot] != box4 || gp3.v35.slotBox5[slot] != box5;
  gp3.v35.slotBox2[slot] = box2;
  gp3.v35.slotBox4[slot] = box4;
  gp3.v35.slotBox5[slot] = box5;
}

void refreshShelfEvolution() {
  updateActiveSlotBoxes();
  engine.extraBox2 = engine.extraBox4 = engine.extraBox5 = 0;
  for (uint8_t slot = 0; slot < 4; ++slot) {
    if (slot == vocab.activePackId) continue;
    engine.extraBox2 += gp3.v35.slotBox2[slot];
    engine.extraBox4 += gp3.v35.slotBox4[slot];
    engine.extraBox5 += gp3.v35.slotBox5[slot];
  }
  const uint8_t stage = engine.pet.stage;
  if (engine.evaluateStage() > stage) {
    gp3.evaluateBranch(engine);
    storage.markDirty();
  }
}

void loadShelfEvolution() {
  VocabProvider other;
  other.useBuiltIn();
  for (uint8_t slot = 0; slot < 4; ++slot) {
    if (slot == vocab.activePackId) continue;
    uint16_t box2 = 0, box4 = 0, box5 = 0;
    if (slot == 0 || other.loadFromLittleFS(slot)) {
      storage.countSlotBoxes(slot, other.wordCount, other.packCrc, box2, box4, box5);
    }
    v35Dirty |= gp3.v35.slotBox2[slot] != box2 || gp3.v35.slotBox4[slot] != box4 || gp3.v35.slotBox5[slot] != box5;
    gp3.v35.slotBox2[slot] = box2;
    gp3.v35.slotBox4[slot] = box4;
    gp3.v35.slotBox5[slot] = box5;
  }
  refreshShelfEvolution();
}

// Particles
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
    if (now - particles[i].bornMs >= particles[i].lifeMs) { particles[i].active = false; continue; }
    particles[i].x += particles[i].vx;
    particles[i].y += particles[i].vy;
  }
}

void drawParticles() {
  for (int i = 0; i < 10; ++i) {
    if (!particles[i].active) continue;
    int px = static_cast<int>(particles[i].x), py = static_cast<int>(particles[i].y);
    if (particles[i].type == 0) drawPixelArt(disp, px, py, ICON_HEART, 8, 7, 1, 1);
    else if (particles[i].type == 1) drawPixelArt(disp, px, py, ICON_STAR, 7, 7, 1, 1);
    else drawPixelArt(disp, px, py, ICON_FISH, 10, 7, 1, 1);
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

void flushAllSaves(uint32_t now, bool force) {
  if (!force && saveRetryAfterMs && static_cast<int32_t>(now - saveRetryAfterMs) < 0) return;
  const bool needStorage = force || storage.shouldFlush(now, false);
  const bool needGp3 = force || (gp3Dirty && needStorage);
  if (!needStorage && !needGp3 && !v35Dirty) return;
  gp3.recordSeen(currentEpoch(now));
  if (needStorage) {
    updateActiveSlotBoxes();
    if (!storage.flush(engine, vocab.packCrc, now, force)) {
      saveRetryAfterMs = now + 15000;
      Serial.println("[WordPet] WARN: storage.flush failed, backing off 15s");
      return;
    }
    saveRetryAfterMs = 0;
  }
  if (needGp3) {
    if (gp3.flush()) gp3Dirty = false;
  }
  if ((force || v35Dirty) && gp3.flushV35()) v35Dirty = false;
}

void flushDirtySaves(uint32_t now) {
  if (storage.dirtyCount > 0 || gp3Dirty || v35Dirty) {
    flushAllSaves(now, true);
  }
}

void finishStudyDayAdvance(bool offline) {
  gp3.v35.dailyMiniFish = 0;
  gp3.v35.offlineDayAdvanced = offline;
  v35Dirty = true;
  if (engine.pet.branch == BRANCH_GUARDIAN) {
    engine.pet.hunger = min<int>(100, engine.pet.hunger + 10);
  }
  if ((curScreen == SCR_NEW_INTRO || curScreen == SCR_QUIZ) && !engine.currentItem()) curScreen = SCR_HOME;
}

bool checkCalendarDay(uint32_t now) {
  const uint32_t previous = gp3.v35.lastAdvanceCalDay;
  const bool wasOffline = gp3.v35.offlineDayAdvanced;
  const bool advanced = gp3.advanceCalendarDay(engine, currentEpoch(now));
  if (advanced) {
    finishStudyDayAdvance(false);
    storage.markDirty();
  }
  v35Dirty |= gp3.v35.lastAdvanceCalDay != previous || gp3.v35.offlineDayAdvanced != wasOffline;
  return advanced;
}

uint8_t grantMiniFish(uint16_t amount, uint32_t now) {
  const uint8_t granted = gp3.grantMiniFish(engine, amount);
  if (granted) {
    v35Dirty = true;
    storage.markDirty();
    flushAllSaves(now, true);
  }
  return granted;
}

// ---------------- Quiz / Rescue / Boss / Sprint / Syllable States ----------------
struct QuizView {
  uint16_t     wordIdx = 0;
  VocabView    word{};
  QuestionType qType = Q_EN_TO_CN;
  char         promptText[36] = "";
  char         optText[4][28]{};
  uint8_t      slotToOpt[4] = {0, 1, 2, 3};
  uint8_t      correctSlot = 0;
  bool         fallbackList = false;
  int          listCursor = 0;

  bool         answered = false;
  bool         wasCorrect = false;
  bool         wasDontKnow = false;
  uint8_t      chosenSlot = 0;
  uint32_t     questionShownAt = 0;
  uint32_t     answeredAt = 0;
  uint32_t     exitRequestedAt = 0;
  bool         exitRequested = false;
  bool         monsterHurt = false;
  bool         monsterTamed = false;
  uint8_t      shownHp = 1, shownMaxHp = 1, shownCombo = 0;
  uint32_t     feverUntil = 0;
  char         statusMsg[36] = "";
  uint16_t     statusCol = Col::WARM_GRAY;
};
static QuizView qv;

static RescueState rescue;
static BossBattle  boss;
static uint32_t    bossDodgeFxUntil = 0;
static char        bossToast[36] = "";

// 60s True/False Sprint
struct SprintState {
  TrueFalsePuzzle puzzle{};
  VocabView       word{};
  VocabView       meaningWord{};
  uint32_t        endAtMs = 0;
  uint16_t        score = 0, total = 0;
  uint8_t         fishEarned = 0;
  uint8_t         combo = 0;
  bool            finished = false;
  bool            answered = false;
  bool            wasCorrect = false;
  uint32_t        answeredAt = 0;
};
static SprintState sprint;

// 3-Chunk Syllable Practice
struct SyllableScreen {
  VocabView      word{};
  SyllablePuzzle puzzle{};
  uint16_t       wordIdx = 0;
  bool           solved = false;
  bool           wrongFlash = false;
  uint32_t       flashUntil = 0;
  uint16_t       cleared = 0;
};
static SyllableScreen syl;

// ESP-NOW Multiplayer Screen
enum MultiMode : uint8_t { MULTI_LOBBY = 0, MULTI_DUEL, MULTI_DUEL_RESULT };
struct MultiScreen {
  MultiMode mode = MULTI_LOBBY;
  uint32_t  seed = 0;
  uint8_t   round = 0;
  uint8_t   myScore = 0, peerScore = 0;
  bool      invitePending = false;
  uint32_t  inviteSentAt = 0;
  uint16_t  myAnswerMs = UINT16_MAX, peerAnswerMs = UINT16_MAX;
  bool      builtInDuel = false;
  uint8_t   fishEarned = 0;
  char      notice[36] = "正在搜索附近掌机...";
};
static MultiScreen ms;
static constexpr uint16_t DUEL_ANSWER_MS = 8000;
static constexpr uint16_t DUEL_SETTLE_MS = 850;

// Evolution celebration
static uint8_t  evolveFromStage = 0, evolveToStage = 1;
static ScreenId evolveReturnScreen = SCR_HOME;
static uint32_t evolveStartMs = 0;
static bool     cardFlipped = false;

// ---------------- Cross-Layout Question Builder ----------------
void buildCrossQuestionForWord(uint16_t wordIdx, QuestionType qType, uint32_t (*rngFn)(), uint32_t now,
                               bool builtInOnly = false) {
  const auto getWord = [builtInOnly](uint16_t idx, VocabView& word) {
    return builtInOnly ? VocabProvider::getBuiltInWord(idx, word) : vocab.getWord(idx, word);
  };
  qv.wordIdx = wordIdx;
  getWord(wordIdx, qv.word);
  qv.qType = qType;
  qv.answered = false;
  qv.exitRequested = false;
  qv.wasCorrect = false;
  qv.wasDontKnow = false;
  qv.monsterHurt = false;
  qv.monsterTamed = false;
  qv.listCursor = 0;
  qv.questionShownAt = now;
  strncpy(qv.statusMsg, "方向选 A不会 B退", sizeof(qv.statusMsg) - 1);
  qv.statusCol = Col::WARM_GRAY;

  uint16_t widths[4] = {0, 0, 0, 0};
  VocabView dist{};

  if (qType == Q_EN_TO_CN) {
    strncpy(qv.promptText, qv.word.en, sizeof(qv.promptText) - 1);
    qv.promptText[sizeof(qv.promptText) - 1] = '\0';
    strncpy(qv.optText[0], qv.word.cnShort, sizeof(qv.optText[0]) - 1);
    for (int i = 0; i < 3; ++i) {
      getWord(qv.word.distractors[i], dist);
      strncpy(qv.optText[i + 1], dist.cnShort, sizeof(qv.optText[i + 1]) - 1);
    }
    for (int i = 0; i < 4; ++i) {
      qv.optText[i][sizeof(qv.optText[i]) - 1] = '\0';
      widths[i] = static_cast<uint16_t>(disp.measureUtf8(qv.optText[i]));
    }
    assignCrossSlots(widths, 0, rngFn, qv.slotToOpt, qv.correctSlot, qv.fallbackList, 120);
  } else if (qType == Q_CN_TO_EN) {
    strncpy(qv.promptText, qv.word.cnFull, sizeof(qv.promptText) - 1);
    qv.promptText[sizeof(qv.promptText) - 1] = '\0';
    strncpy(qv.optText[0], qv.word.en, sizeof(qv.optText[0]) - 1);
    for (int i = 0; i < 3; ++i) {
      getWord(qv.word.distractors[i], dist);
      strncpy(qv.optText[i + 1], dist.en, sizeof(qv.optText[i + 1]) - 1);
    }
    for (int i = 0; i < 4; ++i) {
      qv.optText[i][sizeof(qv.optText[i]) - 1] = '\0';
      widths[i] = static_cast<uint16_t>(strlen(qv.optText[i]) * 6);
    }
    assignCrossSlots(widths, 0, rngFn, qv.slotToOpt, qv.correctSlot, qv.fallbackList, 72);
  } else {
    strncpy(qv.promptText, qv.word.en, sizeof(qv.promptText) - 1);
    qv.promptText[sizeof(qv.promptText) - 1] = '\0';
    size_t len = strlen(qv.promptText);
    uint8_t bp = (qv.word.blankPos < len) ? qv.word.blankPos : (len > 1 ? 1 : 0);
    char correctCh = qv.promptText[bp];
    qv.promptText[bp] = '_';
    qv.optText[0][0] = correctCh; qv.optText[0][1] = '\0';
    for (int i = 0; i < 3; ++i) {
      qv.optText[i + 1][0] = qv.word.blankWrong[i];
      qv.optText[i + 1][1] = '\0';
    }
    for (int i = 0; i < 4; ++i) widths[i] = 12;
    assignCrossSlots(widths, 0, rngFn, qv.slotToOpt, qv.correctSlot, qv.fallbackList, 72);
  }
  input.lockCross(now, 250);
}

void prepareCurrentQuestion(uint32_t now) {
  const ExpeditionItem* item = engine.currentItem();
  if (!item) {
    curScreen = engine.expeditionFinished ? SCR_SUMMARY : SCR_HOME;
    return;
  }
  if (engine.mode == WordPetEngine::DAILY_EXPEDITION && item->isNew && !item->flashcardDone) {
    vocab.getWord(item->wordIdx, qv.word);
    curScreen = SCR_NEW_INTRO;
    input.lockCross(now, 250);
    return;
  }
  curScreen = SCR_QUIZ;
  qv.shownHp = item->hp;
  qv.shownMaxHp = item->maxHp;
  buildCrossQuestionForWord(item->wordIdx, engine.currentQuestionType(), wpRng, now);
}

// ---------------- Companion Protocol Hooks (WebSerial + SoftAP) ----------------
bool switchActivePack(uint8_t packId, uint32_t now) {
  // Persist current book's progress to its own /state/p<old>.bin before switching!
  flushDirtySaves(now);
  if (storage.dirtyCount) return false;
  updateActiveSlotBoxes();

  if (packId == 0) {
    vocab.useBuiltIn();
  } else {
    if (!vocab.loadFromLittleFS(packId)) return false;
  }

  PetSaveV2 keepPet = engine.pet;
  DaySaveV2 keepDay = engine.day;
  StatSaveV2 keepStat = engine.stat;
  CfgSaveV2 keepCfg = engine.cfg;
  keepCfg.activePack = vocab.activePackId;

  if (!storage.load(engine, vocab.wordCount, vocab.packCrc, now, vocab.activePackId)) {
    engine.reset(vocab.wordCount);
  }
  // Always keep latest global pet/day/stat/cfg across book switches while retaining per-slot words!
  engine.pet = keepPet;
  engine.day = keepDay;
  engine.stat = keepStat;
  engine.cfg = keepCfg;
  engine.cancelExpedition();
  codexCursor = 0;
  refreshShelfEvolution();
  storage.markDirty();
  flushAllSaves(now, true);
  return true;
}

bool cycleInstalledPack(uint32_t now) {
  for (uint8_t step = 1; step <= 4; ++step) {
    uint8_t cand = (vocab.activePackId + step) % 4;
    if (cand == vocab.activePackId) return false;
    if (cand == 0 || vocab.hasCustomPack(cand)) {
      return switchActivePack(cand, now);
    }
  }
  return false;
}

void hookGetSnapshot(void*, CompanionSnapshot& out) {
  out = {};
  out.studyDay = engine.day.studyDay;
  out.totalDays = engine.day.totalDays;
  out.fish = engine.pet.fish;
  out.lv = engine.pet.lv;
  out.vocabCount = vocab.wordCount;
  out.dueCount = engine.countDueWords();
  out.overdueCount = engine.countOverdueWords();
  out.monstersTamed = gp3.countTamedWords(engine);
  out.answered = engine.stat.answered;
  out.correct = engine.stat.correct;
  out.lastSyncEpoch = epochSyncedThisBoot ? currentEpoch(millis()) : engine.day.lastSyncEpoch;
  out.tzMin = engine.day.tzMin;
  out.stage = engine.pet.stage;
  out.branch = engine.pet.branch;
  out.hunger = engine.pet.hunger;
  out.mood = engine.pet.mood;
  out.activePack = vocab.activePackId;
  out.decoOwned = gp3.save.decoOwned;
  out.decoEquipped = gp3.save.decoEquipped;
  out.bossWins = gp3.save.bossWins;
  for (uint16_t i = 0; i < vocab.wordCount; ++i) out.boxCounts[engine.words[i].box & 7]++;
  strncpy(out.packName, vocab.packName, sizeof(out.packName) - 1);
  out.tempC = sensorTempC;
  out.lightAdc = sensorLight;
}

uint8_t hookGetWeakWords(void*, WeakWordItem* out, uint8_t maxItems) {
  uint16_t idxs[16]{};
  uint8_t cnt = 0;
  uint8_t cap = min<uint8_t>(maxItems, 16);
  for (uint16_t i = 0; i < vocab.wordCount; ++i) {
    if (engine.words[i].lapses == 0) continue;
    uint8_t pos = cnt;
    while (pos > 0 && engine.words[i].lapses > engine.words[idxs[pos - 1]].lapses) --pos;
    if (pos >= cap) continue;
    if (cnt < cap) ++cnt;
    for (uint8_t k = cnt - 1; k > pos; --k) idxs[k] = idxs[k - 1];
    idxs[pos] = i;
  }
  VocabView w{};
  for (uint8_t i = 0; i < cnt; ++i) {
    vocab.getWord(idxs[i], w);
    strncpy(out[i].en, w.en, sizeof(out[i].en) - 1);
    strncpy(out[i].cnShort, w.cnShort, sizeof(out[i].cnShort) - 1);
    out[i].box = engine.words[idxs[i]].box;
    out[i].lapses = engine.words[idxs[i]].lapses;
  }
  return cnt;
}

uint16_t hookGetDayLogs(void*, CompanionLogItem* out, uint16_t maxItems) {
  uint16_t n = min<uint16_t>(maxItems, static_cast<uint16_t>(dayLog.size()));
  DayLogEntry e{};
  for (uint16_t i = 0; i < n; ++i) {
    dayLog.get(i, e);
    out[i] = {e.studyDay, e.epoch, e.answered, e.correct, e.newLearned, e.promoted};
  }
  return n;
}

void hookOnSyncTime(void*, uint32_t epoch, int16_t tzMin) {
  if (!epoch) return;
  uint32_t now = millis();
  engine.day.lastSyncEpoch = epoch;
  engine.day.tzMin = tzMin;
  syncBootMillis = now;
  epochSyncedThisBoot = true;
  checkCalendarDay(now);
  gp3.shouldEnterBox(engine, epoch);
  gp3.recordSeen(epoch);
  gp3Dirty = true;
  FestivalInfo fest = detectFestival(epoch, tzMin);
  if (fest.festival != FEST_NONE) {
    setSpeech(fest.title, 4500);
  } else {
    setSpeech("时间已同步喵!", 2500);
  }
  flushAllSaves(now, true);
}

bool hookOnSelectPack(void*, uint8_t packId) {
  return switchActivePack(packId, millis());
}

bool hookOnPackReady(void*, uint8_t packId, const char*) {
  bool ok = switchActivePack(packId, millis());
  if (ok) {
    sfx.playChest();
    setSpeech("新词书导入成功!", 3500);
  }
  return ok;
}

bool hookOnDeletePack(void*, uint8_t packId) {
  if (packId == 0 || packId > 3) return false;
  const uint32_t now = millis();
  if (engine.cfg.activePack == packId && !switchActivePack(0, now)) return false;
  if (!vocab.deleteCustomPack(packId)) return false;
  gp3.v35.slotBox2[packId] = gp3.v35.slotBox4[packId] = gp3.v35.slotBox5[packId] = 0;
  v35Dirty = true;
  refreshShelfEvolution();
  flushDirtySaves(now);
  return true;
}

void hookStreamCsv(void*, Print& out) {
  out.print("en,pos,cnShort,box,lapses,dueDay\n");
  VocabView w{};
  for (uint16_t i = 0; i < vocab.wordCount; ++i) {
    vocab.getWord(i, w);
    const WordState& ws = engine.words[i];
    out.printf("%s,%s,%s,%u,%u,%u\n", w.en, w.pos, w.cnShort, ws.box, ws.lapses, ws.dueDay);
  }
}

size_t hookExportBackup(void*, uint8_t* out, size_t capacity) {
  return wp_backup::serializeBackup(engine, gp3.save, dayLog, vocab.packCrc, out, capacity);
}

bool hookRestoreBackup(void*, const uint8_t* data, size_t size) {
  if (!wp_backup::deserializeBackup(data, size, vocab.wordCount, vocab.packCrc,
                                    engine, gp3.save, dayLog)) {
    return false;
  }
  const uint32_t now = millis();
  engine.cfg.activePack = vocab.activePackId;
  sfx.enabled = (engine.cfg.sound != 0);
  epochSyncedThisBoot = false;
  refreshShelfEvolution();
  // An imported WPB1 can have an older logical day. Keep its historical best
  // and let the next completed day start a new sequence.
  if (gp3.v35.lastStreakDay > engine.day.studyDay) {
    gp3.v35.lastStreakDay = 0;
    gp3.v35.lastStreakCalDay = 0;
    gp3.v35.streakDays = 0;
    v35Dirty = true;
  }
  gp3Dirty = true;
  flushAllSaves(now, true);
  // Rewrite day log file from restored ring entries (heap-allocated temp avoids stack spikes)
  if (LittleFS.exists("/log/days.bin")) LittleFS.remove("/log/days.bin");
  std::unique_ptr<DayLogRing> copyLogs(new (std::nothrow) DayLogRing(dayLog));
  if (copyLogs) {
    dayLog = {};
    DayLogEntry e{};
    for (size_t i = 0; i < copyLogs->size(); ++i) {
      if (copyLogs->get(i, e)) dayLog.appendToFile(e);
    }
  }
  sfx.playChest();
  setSpeech("存档已还原喵!", 3500);
  return true;
}

void initCompanionHooks() {
  CompanionHooks h{};
  h.getSnapshot   = hookGetSnapshot;
  h.getWeakWords  = hookGetWeakWords;
  h.getDayLogs    = hookGetDayLogs;
  h.onSyncTime    = hookOnSyncTime;
  h.onSelectPack  = hookOnSelectPack;
  h.onPackReady   = hookOnPackReady;
  h.onDeletePack  = hookOnDeletePack;
  h.streamCsv     = hookStreamCsv;
  h.exportBackup  = hookExportBackup;
  h.restoreBackup = hookRestoreBackup;
  companion.begin(h);
}

// ---------------- Launchers for New Modes ----------------
void beginDailyExpedition(uint32_t now) {
  if (engine.pet.flags & PET_FLAG_IN_BOX) {
    if (rescue.start(engine)) {
      curScreen = SCR_RESCUE;
      buildCrossQuestionForWord(rescue.words[rescue.step], Q_EN_TO_CN, wpRng, now);
      return;
    }
  }
  uint16_t n = engine.startDailyExpedition(vocab.wordCount, wpRng);
  if (n == 0) { setSpeech("今天词都学完啦!", 2500); return; }
  qv.shownCombo = 0;
  qv.feverUntil = 0;
  prepareCurrentQuestion(now);
}

void beginFreePractice(bool wrongOnly, uint32_t now) {
  uint16_t n = engine.startFreePractice(vocab.wordCount, wrongOnly, wpRng);
  if (n == 0) { setSpeech(wrongOnly ? "暂无薄弱词!" : "暂无词库!", 2500); curScreen = SCR_HOME; return; }
  qv.shownCombo = 0;
  qv.feverUntil = 0;
  prepareCurrentQuestion(now);
}

void beginBossBattle(uint32_t now) {
  if (!gp3.startBoss(engine, boss, now, wpRng, true)) {
    setSpeech("魔王暂时休战!", 2000);
    return;
  }
  bossDodgeFxUntil = 0;
  strncpy(bossToast, boss.weekly() ? "周魔王来袭!" : "魔王练手战!", sizeof(bossToast) - 1);
  curScreen = SCR_BOSS;
  buildCrossQuestionForWord(boss.currentWord(), Q_EN_TO_CN, wpRng, now);
}

void nextTrueFalse(uint32_t now) {
  uint16_t idx = wpRng() % vocab.wordCount;
  vocab.getWord(idx, sprint.word);
  uint16_t dIdx = sprint.word.distractors[wpRng() % 3];
  sprint.puzzle = buildTrueFalse(idx, dIdx, wpRng);
  vocab.getWord(sprint.puzzle.meaningIdx, sprint.meaningWord);
  sprint.answered = false;
  input.lockCross(now, 180);
}

void beginTrueFalseSprint(uint32_t now) {
  sprint = {};
  sprint.endAtMs = now + 60000;
  curScreen = SCR_TRUEFALSE;
  nextTrueFalse(now);
}

void nextSyllableWord(uint32_t now) {
  for (int tries = 0; tries < 60; ++tries) {
    uint16_t idx = wpRng() % vocab.wordCount;
    vocab.getWord(idx, syl.word);
    if (buildSyllablePuzzle(syl.word.en, wpRng, syl.puzzle)) {
      syl.wordIdx = idx;
      syl.solved = false;
      syl.wrongFlash = false;
      input.lockCross(now, 220);
      return;
    }
  }
  curScreen = SCR_HOME;
}

void beginSyllablePractice(uint32_t now) {
  syl = {};
  curScreen = SCR_SYLLABLE;
  nextSyllableWord(now);
}

void beginWifiPortal() {
  if (wifiPortal.begin(&companion)) {
    curScreen = SCR_WIFI;
    sfx.playSelect();
  } else {
    sfx.playWrong();
    setSpeech("热点启动失败!", 2500);
  }
}

void beginMultiplayer(uint32_t now) {
  if (multi.begin(engine.pet.stage, engine.pet.branch, gp3.save.decoEquipped, vocab.packCrc)) {
    ms = {};
    strncpy(ms.notice, "搜索附近掌机中...", sizeof(ms.notice) - 1);
    curScreen = SCR_MULTI;
    multi.sendBeacon(now);
  } else {
    sfx.playWrong();
    setSpeech("联机启动失败!", 2500);
  }
}

void buildDuelQuestion(uint32_t now) {
  ms.myAnswerMs = ms.peerAnswerMs = UINT16_MAX;
  const uint16_t count = ms.builtInDuel ? VOCAB_COUNT : vocab.wordCount;
  const uint16_t wordIdx = duelRng() % count;
  buildCrossQuestionForWord(wordIdx, Q_EN_TO_CN, duelRng, now, ms.builtInDuel);
}

void startDuelWithSeed(uint32_t seed, uint32_t packCrc, uint32_t now) {
  ms.mode = MULTI_DUEL;
  ms.seed = seed;
  ms.round = 0;
  ms.myScore = 0;
  ms.peerScore = 0;
  ms.invitePending = false;
  ms.builtInDuel = packCrc != vocab.packCrc;
  ms.fishEarned = 0;
  duelPrngState = seed ? seed : 1;
  buildDuelQuestion(now);
  sfx.playBoot();
}

void nextDuelRound(uint32_t now) {
  if (ms.myAnswerMs != UINT16_MAX || ms.peerAnswerMs != UINT16_MAX) {
    if (ms.myAnswerMs < ms.peerAnswerMs ||
        (ms.myAnswerMs == ms.peerAnswerMs && multi.localWinsTie())) ++ms.myScore;
    else ++ms.peerScore;
  }
  ms.round++;
  if (ms.round >= 5) {
    ms.mode = MULTI_DUEL_RESULT;
    if (ms.myScore > ms.peerScore) {
      ms.fishEarned = grantMiniFish(3, now);
      sfx.playChest();
    } else {
      sfx.playSelect();
    }
    return;
  }
  buildDuelQuestion(now);
}

// ---------------- Shared Drawing Helpers ----------------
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

  // Room decorations & optional festival banner
  drawRoomDecorations(disp, gp3.save.decoEquipped, grassY, now, isNightMode);
  FestivalInfo fest = detectFestival(currentEpoch(now), engine.day.tzMin);
  if (fest.festival != FEST_NONE) {
    drawFestivalBanner(disp, static_cast<uint8_t>(fest.festival), topY, now);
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
  if (engine.pet.stage == 0) {
    cur = engine.countWordsInBoxAtLeast(2) + engine.extraBox2;
    target = 10;
  } else if (engine.pet.stage == 1) {
    cur = engine.countWordsInBoxAtLeast(4) + engine.extraBox4;
    target = 60;
  } else {
    cur = engine.countWordsInBoxAtLeast(5) + engine.extraBox5;
    target = 200;
  }
}

void drawCrossAnswerCards(uint32_t now) {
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
    for (int i = 0; i < 4; ++i) {
      int ry = 43 + i * 17;
      uint16_t bg = Col::PANEL_CARD, bd = Col::BORDER, fg = Col::CREAM;
      if (qv.answered) {
        if (i == qv.correctSlot) { bg = Col::DARK_GREEN; bd = Col::GREEN; fg = Col::WHITE; }
        else if (!qv.wasCorrect && !qv.wasDontKnow && i == qv.chosenSlot) { bg = Col::DARK_RED; bd = Col::RED; fg = Col::WHITE; }
      } else if (i == qv.listCursor) {
        bg = Col::PANEL_SEL; bd = Col::YELLOW; fg = Col::YELLOW;
      }
      disp.fillRoundRect(4, ry, 152, 15, bg);
      disp.roundRect(4, ry, 152, 15, bd);
      disp.drawText(10, ry + 2, qv.optText[qv.slotToOpt[i]], fg);
    }
  }
}

// ---------------- Renderers ----------------
void renderHome(uint32_t now) {
  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_BG);
  char topLeft[28];
  snprintf(topLeft, sizeof(topLeft), "D%u %s", engine.day.studyDay, getBranchName(engine.pet.branch, engine.pet.stage));
  if (disp.measureUtf8(topLeft) > 60) snprintf(topLeft, sizeof(topLeft), "D%u", engine.day.studyDay);
  disp.drawText(3, 2, topLeft, Col::YELLOW);

  drawPixelArt(disp, 66, 4, ICON_FISH, 10, 7, 1, engine.pet.stage);
  char coinBuf[10];
  snprintf(coinBuf, sizeof(coinBuf), "%u", engine.pet.fish);
  disp.drawAsciiStr(78, 5, coinBuf, Col::CYAN, 1);

  char rightBuf[20];
  uint16_t taskColor = Col::GREEN;
  const uint16_t due = engine.countUnansweredDueWords();
  const int newLeft = min<int>(engine.vocabCount - engine.countWordsInBoxAtLeast(1), engine.dailyNewLimit());
  if (gp3.isBossReady(engine)) {
    strcpy(rightBuf, "BOSS!");
    taskColor = Col::RED;
  } else if (due || newLeft) {
    if (due >= 100 || newLeft >= 100) snprintf(rightBuf, sizeof(rightBuf), "D:%u", due ? due : newLeft);
    else snprintf(rightBuf, sizeof(rightBuf), "复%u新%d", due, newLeft);
    taskColor = Col::GOLD;
  } else {
    strcpy(rightBuf, "今日OK");
  }
  disp.drawText(158 - disp.measureUtf8(rightBuf), 2, rightBuf, taskColor);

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

  if (engine.pet.flags & PET_FLAG_IN_BOX) {
    drawCardboardBoxPet(disp, 80, 78, now);
  } else {
    PetMoodAnim anim = petAnim;
    if (now >= petAnimUntil) {
      if (isNightMode) anim = ANIM_SLEEP;
      else if (engine.pet.hunger < 25 || engine.pet.mood < 25) anim = ANIM_SAD;
      else anim = ANIM_IDLE;
    }
    drawPetWithBranch(disp, 80, 77, engine.pet.stage, engine.pet.branch, anim, now, 2);
  }

  if (friendActive && now < friendUntilMs) {
    drawFriendKitty(disp, 80, 76, friendStage, friendBranch, now);
  } else {
    friendActive = false;
  }
  drawParticles();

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

  disp.fillRect(0, 109, SCREEN_W, 19, Col::PANEL_CARD);
  disp.hline(0, 109, SCREEN_W, Col::BORDER);
  const char* t0 = (engine.pet.flags & PET_FLAG_IN_BOX) ? "救援" : "远征";
  const char* TABS[4] = {t0, "闪卡", "商店", "图鉴"};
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

  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawText(4, 2, "新词遭遇!", Col::YELLOW);
  char prog[16];
  snprintf(prog, sizeof(prog), "%u/%u", engine.itemIndex + 1, engine.itemCount);
  disp.drawAsciiStr(126, 4, prog, Col::WARM_GRAY, 1);

  disp.fillRoundRect(6, 19, 148, 86, Col::PANEL_CARD);
  disp.roundRect(6, 19, 148, 86, Col::CYAN);

  drawWordMonster(disp, 122, 24, qv.word.en, qv.word.posId, item->hp, item->maxHp, false, false, now, 2);
  drawMonsterHpBar(disp, 124, 46, item->hp, item->maxHp);
  disp.drawAsciiStr(12, 24, qv.word.pos, Col::CYAN, 1);
  disp.drawAsciiFitCentered(10, 34, 108, 22, qv.word.en, Col::WHITE, 2);
  disp.hline(14, 60, 132, Col::BORDER);
  disp.drawTextCentered(67, qv.word.cnFull, Col::YELLOW);
  disp.drawTextCentered(86, "记住了就迎战词怪!", Col::GREEN);

  bool pulse = ((now / 400) % 2) == 0;
  disp.drawTextCentered(111, "按A迎战  B返回", pulse ? Col::YELLOW : Col::CREAM);
}

void renderQuiz(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  bool feverActive = (qv.feverUntil > now);
  uint16_t feverDur = getBranchPerks(engine.pet.branch).feverDurationMs;
  int feverPct = feverActive ? static_cast<int>((qv.feverUntil - now) * 100 / feverDur)
                             : min<int>(100, qv.shownCombo * 20);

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

  if (feverActive) juice.drawFeverBackdrop(disp, 11, 29, now);
  else disp.fillRect(0, 11, SCREEN_W, 29, Col::PANEL_BG);
  disp.hline(0, 40, SCREEN_W, Col::BORDER);

  drawWordMonster(disp, 134, 14, qv.word.en, qv.word.posId, qv.shownHp, qv.shownMaxHp,
                  qv.monsterHurt, qv.monsterTamed, now, 2);

  if (qv.qType == Q_EN_TO_CN) {
    disp.drawAsciiFitCentered(2, 13, 128, 25, qv.promptText, Col::WHITE, 2);
  } else if (qv.qType == Q_CN_TO_EN) {
    disp.drawTextWrapped2Lines(2, 12, 128, 27, qv.promptText, Col::YELLOW);
  } else {
    disp.drawAsciiFitCentered(2, 12, 128, 16, qv.promptText, Col::WHITE, 2);
    disp.drawText(6, 27, qv.word.cnShort, Col::CYAN);
  }

  drawCrossAnswerCards(now);
  juice.drawQuizBottomBar(disp, engine.pet.stage, now, feverActive, feverPct,
                          qv.exitRequested ? "再按B退出远征" : qv.statusMsg,
                          qv.exitRequested ? Col::YELLOW : qv.statusCol);
  juice.drawQuizFx(disp, now);
}

void renderRescue(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  disp.fillRect(0, 0, SCREEN_W, 11, Col::PANEL_CARD);
  char hdr[24];
  snprintf(hdr, sizeof(hdr), "寻宠救援 %u/%u", rescue.step + 1, max<uint8_t>(1, rescue.count));
  disp.drawText(3, 0, hdr, Col::YELLOW);

  disp.fillRect(0, 11, SCREEN_W, 29, Col::PANEL_BG);
  disp.hline(0, 40, SCREEN_W, Col::BORDER);
  disp.drawAsciiFitCentered(2, 13, 118, 25, qv.promptText, Col::WHITE, 2);
  drawCardboardBoxPet(disp, 138, 39, now);

  drawCrossAnswerCards(now);
  const char* tip = rescue.showHint ? "选绿框词带它回家!" : "答对3词小喵出箱!";
  juice.drawQuizBottomBar(disp, engine.pet.stage, now, false, (rescue.step * 100) / max<uint8_t>(1, rescue.count),
                          tip, rescue.showHint ? Col::GREEN : Col::CYAN);
}

void renderBoss(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  bool charging = (boss.phase == BossPhase::BOSS_CHARGING);
  int chargePct = static_cast<int>((boss.chargeElapsedMs(now) * 100) / BossBattle::CHARGE_MS);
  bool dodged = (now < bossDodgeFxUntil);

  disp.fillRect(0, 0, SCREEN_W, 11, charging ? Col::DARK_RED : Col::PANEL_CARD);
  char hdr[28];
  snprintf(hdr, sizeof(hdr), "魔王HP:%u 盾:%u", boss.bossHp, boss.playerShield);
  disp.drawText(3, 0, hdr, charging ? Col::YELLOW : Col::RED);

  disp.fillRect(0, 11, SCREEN_W, 29, charging ? rgb565(56, 18, 28) : Col::PANEL_BG);
  disp.hline(0, 40, SCREEN_W, charging ? Col::RED : Col::BORDER);
  disp.drawAsciiFitCentered(2, 13, 114, 24, qv.promptText, Col::WHITE, 2);
  drawBossMonster(disp, 136, 25, boss.bossHp, BossBattle::MAX_HP, charging, chargePct, qv.monsterHurt, dodged, now);

  drawCrossAnswerCards(now);
  const char* msg = charging ? "捂Light窗/按A躲!" :
      (dodged ? (boss.weekly() ? "完美躲避! +1鱼" : "完美躲避!") : bossToast);
  juice.drawQuizBottomBar(disp, engine.pet.stage, now, charging, charging ? chargePct : (boss.bossHp * 20),
                          msg, charging ? Col::YELLOW : (dodged ? Col::CYAN : Col::CREAM));
  juice.drawQuizFx(disp, now);
}

void renderTrueFalse(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  if (sprint.finished) {
    disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
    disp.drawTextCentered(2, "快判冲刺结算!", Col::YELLOW);
    drawPetWithBranch(disp, 34, 68, engine.pet.stage, engine.pet.branch, ANIM_HAPPY, now, 2);
    char l1[28], l2[28];
    snprintf(l1, sizeof(l1), "答对: %u/%u", sprint.score, sprint.total);
    snprintf(l2, sizeof(l2), "奖励鱼干: +%u", sprint.fishEarned);
    disp.drawText(68, 30, l1, Col::GREEN);
    disp.drawText(68, 50, l2, Col::CYAN);
    disp.drawTextCentered(108, "按A返回主页", Col::YELLOW);
    return;
  }

  int remSec = (sprint.endAtMs > now) ? static_cast<int>((sprint.endAtMs - now) / 1000) : 0;
  disp.fillRect(0, 0, SCREEN_W, 14, Col::PANEL_CARD);
  char top[28];
  snprintf(top, sizeof(top), "快判 %ds 分:%u", remSec, sprint.score);
  disp.drawText(4, 1, top, remSec <= 10 ? Col::RED : Col::CYAN);

  disp.fillRoundRect(6, 18, 148, 44, Col::PANEL_CARD);
  disp.roundRect(6, 18, 148, 44, Col::BORDER);
  disp.drawAsciiFitCentered(10, 21, 140, 18, sprint.word.en, Col::WHITE, 2);
  disp.drawTextCentered(44, sprint.meaningWord.cnShort, Col::YELLOW);

  uint16_t lBg = Col::PANEL_CARD, rBg = Col::PANEL_CARD;
  if (sprint.answered) {
    if (sprint.puzzle.isTrue) rBg = Col::DARK_GREEN; else lBg = Col::DARK_GREEN;
    if (!sprint.wasCorrect) { if (sprint.puzzle.isTrue) lBg = Col::DARK_RED; else rBg = Col::DARK_RED; }
  }
  juice.drawCrossCard(disp, SLOT_LEFT,  4,  68, 74, 38, lBg, Col::RED,   false);
  juice.drawCrossCard(disp, SLOT_RIGHT, 82, 68, 74, 38, rBg, Col::GREEN, false);
  disp.drawTextCentered(112, "左:不对  右:对  B退", Col::WARM_GRAY);
  disp.drawText(22, 81, "不对 X", Col::RED);
  disp.drawText(104, 81, "正确 O", Col::GREEN);
}

void renderSyllable(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  disp.fillRect(0, 0, SCREEN_W, 14, Col::PANEL_CARD);
  char top[28];
  snprintf(top, sizeof(top), "音节拼词 已拼:%u", syl.cleared);
  disp.drawText(4, 1, top, Col::PURPLE);

  disp.fillRoundRect(4, 17, 152, 34, Col::PANEL_CARD);
  disp.roundRect(4, 17, 152, 34, syl.solved ? Col::GREEN : (syl.wrongFlash ? Col::RED : Col::BORDER));
  disp.drawTextCentered(20, syl.word.cnFull, Col::YELLOW);

  // Assembled chunks progress
  char built[28] = "";
  for (uint8_t i = 0; i < syl.puzzle.step; ++i) {
    size_t curLen = strlen(built);
    size_t cLen = syl.puzzle.chunks[i].size();
    if (curLen + cLen < sizeof(built) - 1) {
      memcpy(built + curLen, syl.puzzle.chunks[i].data(), cLen);
      built[curLen + cLen] = '\0';
    }
  }
  if (syl.puzzle.step < 3) strncat(built, "...", sizeof(built) - strlen(built) - 1);
  disp.drawAsciiFitCentered(8, 35, 144, 14, built, syl.solved ? Col::GREEN : Col::CYAN, 2);

  // 3 chunk cards: UP, LEFT, RIGHT
  static constexpr uint8_t SLOTS[3] = {SLOT_UP, SLOT_LEFT, SLOT_RIGHT};
  static constexpr int SX[3] = {36, 4, 82};
  static constexpr int SY[3] = {55, 79, 79};
  static constexpr int SW[3] = {88, 74, 74};
  static constexpr int SH[3] = {20, 26, 26};
  for (int i = 0; i < 3; ++i) {
    uint8_t slot = SLOTS[i];
    uint8_t chunkIdx = syl.puzzle.slotToChunk[slot];
    bool used = false;
    for (uint8_t t = 0; t < syl.puzzle.step; ++t) if (syl.puzzle.taps[t] == slot) used = true;
    uint16_t bg = used ? Col::DARK_GREEN : Col::PANEL_CARD;
    uint16_t bd = used ? Col::GREEN : Col::YELLOW;
    juice.drawCrossCard(disp, slot, SX[i], SY[i], SW[i], SH[i], bg, bd, false);
    if (chunkIdx < 3) {
      char cbuf[12]{};
      size_t n = min<size_t>(sizeof(cbuf) - 1, syl.puzzle.chunks[chunkIdx].size());
      memcpy(cbuf, syl.puzzle.chunks[chunkIdx].data(), n);
      disp.drawAsciiFitCentered(SX[i] + 3, SY[i] + 2, SW[i] - 6, SH[i] - 4, cbuf, used ? Col::GREEN : Col::WHITE, 2);
    }
  }
  disp.drawTextCentered(112, "左上右拼词 A撤 B退", Col::WARM_GRAY);
}

void renderSummary(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const ExpeditionSummary& s = engine.summary;
  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
  disp.drawTextCentered(2, s.wasGolden ? "黄金远征胜利!" : "远征胜利!", Col::YELLOW);
  drawPetWithBranch(disp, 32, 64, engine.pet.stage, engine.pet.branch, ANIM_HAPPY, now, 2);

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
  snprintf(nextMsg, sizeof(nextMsg), "待复习:%u  已驯怪:%u", engine.countDueWords(), gp3.countTamedMonsters(vocab.wordCount));
  disp.drawTextCentered(91, nextMsg, Col::CREAM);
  disp.drawTextCentered(113, "按A返回主页", Col::YELLOW);
}

void renderCard(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const ExpeditionItem* item = engine.currentItem();
  if (!item) return;
  VocabView w{};
  vocab.getWord(item->wordIdx, w);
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
    disp.drawTextCentered(86, "A排入待考  右下一词", Col::CYAN);
  }
  disp.drawTextCentered(112, cardFlipped ? "A待考 右跳过 B返" : "A翻卡 上下换词 B返", Col::WARM_GRAY);
}

void renderShop(uint32_t now) {
  drawPetRoom(0, 62, now);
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
  drawPetWithBranch(disp, 80, 59, engine.pet.stage, engine.pet.branch, anim, now, 2);
  drawParticles();

  disp.fillRect(0, 62, SCREEN_W, 66, Col::PANEL_BG);
  disp.hline(0, 62, SCREEN_W, Col::BORDER);

  // Shop tab header: 零食 / 装扮
  disp.drawText(6, 64, shopTab == 0 ? "[零食]" : " 零食 ", shopTab == 0 ? Col::YELLOW : Col::WARM_GRAY);
  disp.drawText(54, 64, shopTab == 1 ? "[装扮]" : " 装扮 ", shopTab == 1 ? Col::YELLOW : Col::WARM_GRAY);
  disp.drawAsciiStr(110, 67, "L/R Tab", Col::CYAN, 1);

  int startIdx = max(0, shopIdx - 2);
  for (int row = 0; row < 3; ++row) {
    int i = startIdx + row;
    int ry = 78 + row * 16;
    bool sel = (i == shopIdx);
    disp.fillRoundRect(4, ry, 152, 15, sel ? Col::PANEL_SEL : Col::PANEL_CARD);
    disp.roundRect(4, ry, 152, 15, sel ? Col::YELLOW : Col::BORDER);

    if (shopTab == 0) {
      static const char* const NAMES[5] = {"摸摸头", "小鱼干", "热牛奶", "豪华蛋糕", "补签护盾"};
      static const char* const DESCS[5] = {"免费+心情", "2鱼+25饱", "5鱼+45饱", "10鱼全满", "25鱼"};
      disp.drawText(8, ry + 1, NAMES[i], sel ? Col::YELLOW : Col::WHITE);
      int dw = disp.measureUtf8(DESCS[i]);
      disp.drawText(152 - dw, ry + 1, DESCS[i], sel ? Col::CYAN : Col::WARM_GRAY);
    } else {
      static const char* const DNAMES[4] = {"木书架", "猫爬架", "暖台灯", "小鱼缸"};
      uint8_t bit = 1u << i;
      bool owned = (gp3.save.decoOwned & bit) != 0;
      bool eq = (gp3.save.decoEquipped & bit) != 0;
      char desc[20];
      if (owned) snprintf(desc, sizeof(desc), eq ? "已摆放" : "已拥有");
      else snprintf(desc, sizeof(desc), "%u鱼购买", GameplayV3::DECO_PRICES[i]);
      disp.drawText(8, ry + 1, DNAMES[i], sel ? Col::YELLOW : Col::WHITE);
      int dw = disp.measureUtf8(desc);
      disp.drawText(152 - dw, ry + 1, desc, eq ? Col::GREEN : (sel ? Col::CYAN : Col::WARM_GRAY));
    }
  }
}

void renderStats(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  const char* titles[3] = {"成长与词盒", "词怪图鉴", "玩法与联机"};
  disp.drawText(4, 2, titles[statsPage], Col::YELLOW);
  char pg[10];
  snprintf(pg, sizeof(pg), "<%d/3>", statsPage + 1);
  disp.drawAsciiStr(122, 4, pg, Col::CYAN, 1);

  if (statsPage == 0) {
    disp.fillRoundRect(4, 18, 152, 52, Col::PANEL_CARD);
    disp.roundRect(4, 18, 152, 52, Col::BORDER);
    char l1[40], l2[40], l3[40];
    snprintf(l1, sizeof(l1), "第%u天 %s", engine.day.totalDays, vocab.packName);
    snprintf(l2, sizeof(l2), "答对:%lu 连击:%u 魔王:%u", (unsigned long)engine.stat.correct, engine.stat.bestCombo, gp3.save.bossWins);
    snprintf(l3, sizeof(l3), "连签%u天 盾:%u %.0fC", gp3.v35.streakDays, gp3.v35.streakShields, sensorTempC);
    disp.drawText(8, 21, l1, Col::GREEN);
    disp.drawText(8, 36, l2, Col::CYAN);
    disp.drawText(8, 51, l3, Col::CREAM);

    disp.fillRoundRect(4, 73, 152, 41, Col::PANEL_CARD);
    disp.roundRect(4, 73, 152, 41, Col::BORDER);
    uint16_t bCnt[8]{};
    for (uint16_t i = 0; i < vocab.wordCount; ++i) bCnt[engine.words[i].box & 7]++;
    for (int b = 0; b < 8; ++b) {
      int bx = 11 + b * 18;
      int barH = min<int>(22, (bCnt[b] * 22 + 29) / max<int>(1, (b == 0 ? 300 : 80)));
      if (bCnt[b] > 0 && barH < 2) barH = 2;
      uint16_t col = (b == 0) ? Col::WARM_GRAY : (b <= 2 ? Col::ORANGE : (b <= 4 ? Col::CYAN : Col::GREEN));
      disp.fillRect(bx, 101 - barH, 10, barH, col);
      char num[4]; snprintf(num, sizeof(num), "%d", b);
      disp.drawAsciiStr(bx + 2, 104, num, Col::CREAM, 1);
    }
    disp.drawTextCentered(115, "左右翻页  B返回", Col::WARM_GRAY);
  } else if (statsPage == 1) {
    uint16_t totalTamed = gp3.countTamedWords(engine);
    if (totalTamed == 0) {
      disp.drawTextCentered(52, "还没驯服词怪哦!", Col::WARM_GRAY);
      disp.drawTextCentered(72, "去远征击败新词怪吧", Col::CYAN);
    } else {
      // Find codexCursor-th tamed monster
      int targetIdx = codexCursor % totalTamed;
      uint16_t foundWord = 0;
      for (uint16_t i = 0, seen = 0; i < vocab.wordCount; ++i) {
        if (gp3.isWordTamed(engine.words[i])) {
          if (seen == targetIdx) { foundWord = i; break; }
          seen++;
        }
      }
      VocabView w{};
      vocab.getWord(foundWord, w);
      disp.fillRoundRect(6, 20, 148, 88, Col::PANEL_CARD);
      disp.roundRect(6, 20, 148, 88, Col::CYAN);
      drawWordMonster(disp, 18, 32, w.en, w.posId, 1, 1, false, true, now, 2);
      disp.drawAsciiFitCentered(54, 28, 94, 18, w.en, Col::WHITE, 2);
      disp.drawText(56, 52, w.cnFull, Col::YELLOW);
      char meta[32];
      snprintf(meta, sizeof(meta), "Box:%u 序号:%d/%u", engine.words[foundWord].box, targetIdx + 1, totalTamed);
      disp.drawText(14, 86, meta, Col::GREEN);
    }
    disp.drawTextCentered(113, "上下浏览  左右翻页", Col::WARM_GRAY);
  } else {
    char packItem[36], newItem[24];
    snprintf(packItem, sizeof(packItem), "切词书:%s", vocab.packName);
    snprintf(newItem, sizeof(newItem), "每日新词:%u", engine.cfg.newPerDay);
    const char* items[MENU_CNT] = {
      engine.cfg.sound ? "游戏音效: 开" : "游戏音效: 关",
      packItem,
      gp3.isBossReady(engine) ? "挑战7日魔王[周奖]" : "挑战魔王(练手)",
      "60秒快判冲刺",
      "音节拼词练习",
      "Wi-Fi家长模式",
      "双机联机(ESP-NOW)",
      "自由练习(全词库)",
      "薄弱词强化练习",
      "进入星空屏保",
      newItem,
      "传感器自检校准",
      "长按A清空存档"
    };
    int startIdx = max(0, min(menuIdx - 1, MENU_CNT - 4));
    for (int r = 0; r < 4; ++r) {
      int i = startIdx + r;
      int ry = 20 + r * 22;
      bool sel = (i == menuIdx);
      disp.fillRoundRect(4, ry, 152, 18, sel ? Col::PANEL_SEL : Col::PANEL_CARD);
      disp.roundRect(4, ry, 152, 18, sel ? Col::YELLOW : Col::BORDER);
      uint16_t fg = (i == MENU_CNT - 1 && sel) ? Col::RED : (sel ? Col::YELLOW : Col::CREAM);
      disp.drawText(10, ry + 3, items[i], fg);
      if (i == MENU_CNT - 1 && sel && input.isDown(BTN_A)) {
        int pct = min<int>(100, static_cast<int>((input.heldMs(BTN_A, now) * 100) / 1500));
        drawProgressBar(98, ry + 5, 52, 8, pct, Col::RED, Col::PANEL_BG);
      }
    }
    disp.drawTextCentered(113, "上下选 A进 左右翻", Col::WARM_GRAY);
  }
}

void renderSensorCal() {
  disp.clear(Col::PANEL_BG);
  disp.drawTextCentered(3, "传感器自检校准", Col::YELLOW);
  char line[36];
  snprintf(line, sizeof(line), "Light(36) %d %umV", sensorLight, sensorLightMv);
  disp.drawText(5, 25, line, Col::CYAN);
  snprintf(line, sizeof(line), "Temp(39) %d %umV", sensorTempAdc, sensorTempMv);
  disp.drawText(5, 41, line, Col::CYAN);
  snprintf(line, sizeof(line), "室温 %.1f°C", sensorTempC);
  disp.drawText(5, 57, line, Col::CREAM);
  snprintf(line, sizeof(line), "%s 亮:%u 暗:%u", gp3.v35.lightCalibrated ? "已校准" : "未校准",
           gp3.v35.lightBrightAdc, gp3.v35.lightDarkAdc);
  disp.drawText(5, 73, line, Col::CREAM);
  const char* hint = "按A记录环境亮光";
  if (lightCalStep == 1) hint = "捂下方Light窗按A";
  else if (lightCalStep == 2) hint = "亮暗太近 按A重试";
  else if (lightCalStep == 3) hint = "校准已保存";
  else if (lightCalStep == 4) hint = "保存失败 按A重试";
  disp.drawTextCentered(94, hint, Col::YELLOW);
  disp.drawTextCentered(113, "B返回菜单", Col::WARM_GRAY);
}

void renderWifi(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
  disp.drawTextCentered(2, "Wi-Fi 家长模式", Col::CYAN);

  disp.fillRoundRect(6, 20, 148, 86, Col::PANEL_CARD);
  disp.roundRect(6, 20, 148, 86, Col::CYAN);
  disp.drawText(12, 24, "手机连热点:", Col::WARM_GRAY);
  disp.drawAsciiStr(12, 40, wifiPortal.ssid(), Col::YELLOW, 1);
  disp.drawText(12, 54, "浏览器打开:", Col::WARM_GRAY);
  disp.drawAsciiStr(12, 70, "http://192.168.4.1", Col::GREEN, 1);

  char cli[28];
  snprintf(cli, sizeof(cli), "已连接设备: %d", wifiPortal.clientCount());
  disp.drawText(12, 86, cli, Col::CREAM);

  disp.drawTextCentered(112, "按B关闭热点返回", Col::ORANGE);
}

void renderMulti(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  if (ms.mode == MULTI_LOBBY) {
    disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
    disp.drawTextCentered(2, "ESP-NOW 双机联机", Col::CYAN);

    if (multi.peerFound()) {
      drawPetWithBranch(disp, 48, 66, engine.pet.stage, engine.pet.branch, ANIM_HAPPY, now, 2);
      drawFriendKitty(disp, 96, 62, multi.peerStage(), multi.peerBranch(), now);
      char pbuf[24];
      snprintf(pbuf, sizeof(pbuf), "已发现掌机 #%04X", multi.peerTag());
      disp.drawTextCentered(72, pbuf, Col::GREEN);
      disp.drawTextCentered(88, "A:5题抢答  右:串门赠礼", Col::YELLOW);
    } else {
      drawPetWithBranch(disp, 80, 66, engine.pet.stage, engine.pet.branch, ANIM_IDLE, now, 2);
      disp.drawTextCentered(78, ms.notice, Col::CYAN);
    }
    disp.drawTextCentered(112, "按B断开联机返回", Col::WARM_GRAY);
  } else if (ms.mode == MULTI_DUEL) {
    disp.fillRect(0, 0, SCREEN_W, 11, Col::PANEL_CARD);
    const uint32_t elapsed = now - qv.questionShownAt;
    const uint32_t seconds = elapsed >= DUEL_ANSWER_MS ? 0 : (DUEL_ANSWER_MS - elapsed + 999) / 1000;
    char hdr[40];
    snprintf(hdr, sizeof(hdr), "%u/5 我:%u 友:%u %lus", ms.round + 1, ms.myScore, ms.peerScore,
             static_cast<unsigned long>(seconds));
    disp.drawText(3, 0, hdr, Col::YELLOW);
    disp.fillRect(0, 11, SCREEN_W, 29, Col::PANEL_BG);
    disp.hline(0, 40, SCREEN_W, Col::BORDER);
    disp.drawAsciiFitCentered(4, 13, 152, 25, qv.promptText, Col::WHITE, 2);
    drawCrossAnswerCards(now);
    juice.drawQuizBottomBar(disp, engine.pet.stage, now, false, (ms.round + 1) * 20, qv.statusMsg, qv.statusCol);
  } else {
    disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
    disp.drawTextCentered(2, ms.myScore > ms.peerScore ? "抢答胜利!" :
        (ms.myScore == ms.peerScore ? "抢答平局" : "再接再厉!"), Col::YELLOW);
    char sc[28];
    snprintf(sc, sizeof(sc), "最终比分  %u : %u", ms.myScore, ms.peerScore);
    disp.drawTextCentered(54, sc, Col::CYAN);
    snprintf(sc, sizeof(sc), "奖励鱼干: +%u", ms.fishEarned);
    disp.drawTextCentered(74, sc, Col::GREEN);
    disp.drawTextCentered(104, "按A回大厅  B退出", Col::CREAM);
  }
}

void renderEvolve(uint32_t now) {
  disp.clear(Col::SKY_NIGHT);
  for (int i = 0; i < 12; ++i) {
    int sx = (i * 37 + (now / 40)) % (SCREEN_W - 8);
    int sy = (i * 23 + (i % 3) * 15) % (SCREEN_H - 20);
    if (((now / 150) + i) % 2 == 0) drawPixelArt(disp, sx, sy, ICON_STAR, 7, 7, 1, 3);
  }
  disp.drawTextCentered(8, "恭喜!宠物进化啦!", Col::YELLOW);
  bool flashOld = ((now - evolveStartMs) < 1200) && (((now / 120) % 2) == 0);
  drawPetWithBranch(disp, 80, 82, flashOld ? evolveFromStage : evolveToStage, engine.pet.branch, ANIM_HAPPY, now, 2);

  char msg[36];
  snprintf(msg, sizeof(msg), "新形态: %s", getBranchName(engine.pet.branch, evolveToStage));
  disp.drawTextCentered(90, msg, Col::CYAN);
  if (now - evolveStartMs > 1200) disp.drawTextCentered(110, "按A继续冒险", Col::CREAM);
}

// ---------------- Logic Handlers ----------------
void enterScreensaver(uint32_t now) {
  curScreen = SCR_SCREENSAVER;
  juice.drawScreensaver(disp, engine.pet.stage, now);
  disp.show();
}

void exitScreensaver() {
  curScreen = SCR_HOME;
  sfx.playMove();
}

// Unified selector supporting both 1-press cross layout and fallback list layout.
int8_t pollQuizSlot(uint32_t now, bool& outWobble) {
  outWobble = false;
  if (!qv.fallbackList) {
    return input.pollCrossSubmit(now, outWobble);
  }
  if (input.justPressed(BTN_UP))   { qv.listCursor = (qv.listCursor + 3) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { qv.listCursor = (qv.listCursor + 1) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_A))    return static_cast<int8_t>(qv.listCursor);
  return -1;
}

void handleHome(uint32_t now) {
  if (input.justPressed(BTN_LEFT))  { homeTab = (homeTab + 3) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_RIGHT)) { homeTab = (homeTab + 1) % 4; sfx.playMove(); }
  if (input.justPressed(BTN_B)) {
    sfx.playSelect();
    statsPage = 2; menuIdx = 0; curScreen = SCR_STATS;
    return;
  }
  if (input.justPressed(BTN_A)) {
    sfx.playSelect();
    if (homeTab == 0) beginDailyExpedition(now);
    else if (homeTab == 1) { engine.startFlashcardDeck(vocab.wordCount, wpRng); cardFlipped = false; curScreen = SCR_CARD; }
    else if (homeTab == 2) { curScreen = SCR_SHOP; shopIdx = 0; }
    else { curScreen = SCR_STATS; statsPage = 0; menuIdx = 0; }
    return;
  }

  if (now - input.lastAnyInputMs >= SCREENSAVER_IDLE_MS) {
    enterScreensaver(now);
    return;
  }

  if (now > speechUntil && now - lastBubbleMs > 5000) {
    lastBubbleMs = now;
    uint16_t due = engine.countUnansweredDueWords();
    if (engine.pet.flags & PET_FLAG_IN_BOX) setSpeech("去找遗忘的单词了...", 4000);
    else if (gp3.isBossReady(engine)) setSpeech("7日魔王来啦!快去打!", 4000);
    else if (engine.pet.hunger < 30) setSpeech("肚子饿了,快去远征!", 4000);
    else if (due > 0) { char b[40]; snprintf(b, sizeof(b), "有%u个词待复习!", due); setSpeech(b, 4000); }
    else if (isNightMode) setSpeech("天黑啦,晚安喵~", 4000);
    else if (engine.day.goldenLeft > 0) setSpeech("黄金远征双倍鱼干!", 4000);
    else {
      static const char* const Q[] = {"一起远征背词吧!", "今天也要加油喵!", "想吃小鱼干~", "元气满满喵!"};
      setSpeech(Q[esp_random() % 4], 3500);
    }
  }
}

void handleNewIntro(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack(); engine.cancelExpedition(); flushDirtySaves(now); curScreen = SCR_HOME; return;
  }
  if (input.justPressed(BTN_A)) {
    sfx.playSelect(); engine.markIntroSeen(); prepareCurrentQuestion(now);
  }
}

void applyQuizChoice(uint8_t slot, bool isDontKnow, uint32_t now) {
  qv.answered = true;
  qv.wasDontKnow = isDontKnow;
  qv.chosenSlot = slot;
  qv.answeredAt = now;

  if (!isDontKnow && now > qv.questionShownAt) {
    gp3.recordAnswerTime(min<uint32_t>(15000, now - qv.questionShownAt));
    gp3Dirty = true;
  }

  const bool daily = engine.mode == WordPetEngine::DAILY_EXPEDITION;
  const bool requeue = engine.currentItem()->isRequeue;
  const uint8_t miniFishBefore = gp3.miniFishRemaining();
  engine.miniFishCapRemaining = miniFishBefore;
  bool correct = (!isDontKnow) && (slot == qv.correctSlot);
  AnswerOutcome out = engine.submitAnswer(correct, isDontKnow);
  const bool paidMiniFish = engine.miniFishCapRemaining < miniFishBefore;
  if (paidMiniFish) {
    gp3.v35.dailyMiniFish += miniFishBefore - engine.miniFishCapRemaining;
    v35Dirty = true;
  }
  qv.wasCorrect = out.correct;
  qv.shownCombo = out.combo;

  BranchPerks perks = getBranchPerks(engine.pet.branch);
  if (out.feverTriggered) qv.feverUntil = now + perks.feverDurationMs;
  if (out.promoted && perks.promotionBonusExp > 0) engine.pet.exp += perks.promotionBonusExp;

  static constexpr int SLOT_CX[4] = {80, 119, 80, 40};
  static constexpr int SLOT_CY[4] = {50, 76, 102, 76};

  if (out.correct) {
    qv.monsterHurt = true;
    if (qv.shownHp > 0) qv.shownHp--;
    qv.monsterTamed = out.monsterDefeated;
    if (!requeue) {
      engine.pet.hunger = min<int>(100, engine.pet.hunger + (out.monsterDefeated ? 8 : 3));
      engine.pet.mood = min<int>(100, engine.pet.mood + 4);
    }

    bool feverNow = (qv.feverUntil > now);
    int popVal = out.fishGained > 0 ? out.fishGained : (out.expGained > 0 ? out.expGained : 1);
    juice.triggerHit(SLOT_CX[slot], SLOT_CY[slot], popVal, out.combo, feverNow, now);

    if (out.monsterDefeated) {
      sfx.playMonsterDefeat();
      if (out.fishGained > 0) snprintf(qv.statusMsg, sizeof(qv.statusMsg), "驯服词怪! +%u鱼", out.fishGained);
      else snprintf(qv.statusMsg, sizeof(qv.statusMsg), requeue ? "补练通过!" : "驯服词怪!");
    } else {
      sfx.playComboStep(out.combo);
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "命中! 怪血:%u", qv.shownHp);
    }
    qv.statusCol = Col::GREEN;

    if (out.evolved) {
      gp3.evaluateBranch(engine);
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
      if (out.comboBroken) sfx.playComboBreak(); else sfx.playWrong();
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "答错了 再记一遍");
      qv.statusCol = Col::RED;
    }
  }

  storage.markDirty();
  if (engine.expeditionFinished) {
    const uint32_t epoch = currentEpoch(now);
    const uint32_t calDay = WordPetEngine::localStudyCalendarDay(epoch, engine.day.tzMin);
    if (daily && gp3.recordDailyCompletion(engine.day.studyDay, calDay)) v35Dirty = true;
    DayLogEntry logE{
      engine.day.studyDay, epoch,
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.answered)),
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.correct)),
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.newLearned)),
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.promoted))
    };
    dayLog.appendToFile(logE);
  }
  flushAllSaves(now, engine.expeditionFinished || paidMiniFish);
}

void handleQuiz(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    if (qv.exitRequested && now - qv.exitRequestedAt <= 2000) {
      sfx.playBack(); engine.cancelExpedition(); flushDirtySaves(now); curScreen = SCR_HOME; return;
    }
    qv.exitRequested = true;
    qv.exitRequestedAt = now;
    return;
  }
  if (qv.exitRequested && now - qv.exitRequestedAt <= 2000) return;
  qv.exitRequested = false;
  const bool pressedA = now - qv.questionShownAt >= 400 && input.justPressed(BTN_A);
  if (qv.answered) {
    uint32_t waitMs = qv.wasCorrect ? 650 : 1250;
    if ((now - qv.answeredAt >= waitMs) || pressedA) {
      if (engine.expeditionFinished) {
        sfx.playChest();
        flushDirtySaves(now);
        curScreen = SCR_SUMMARY;
      } else {
        prepareCurrentQuestion(now);
      }
    }
    return;
  }
  if (!qv.fallbackList) {
    if (pressedA) { applyQuizChoice(qv.correctSlot, true, now); return; }
    bool wobble = false;
    int8_t dirSlot = input.pollCrossSubmit(now, wobble);
    if (wobble) { juice.triggerWobble(now); sfx.playWobble(); }
    else if (dirSlot >= 0 && dirSlot < 4) applyQuizChoice(static_cast<uint8_t>(dirSlot), false, now);
  } else {
    if (input.justPressed(BTN_UP))   { qv.listCursor = (qv.listCursor + 3) % 4; sfx.playMove(); }
    if (input.justPressed(BTN_DOWN)) { qv.listCursor = (qv.listCursor + 1) % 4; sfx.playMove(); }
    if (pressedA) applyQuizChoice(static_cast<uint8_t>(qv.listCursor), false, now);
  }
}

void handleRescue(uint32_t now) {
  if (input.justPressed(BTN_B)) { sfx.playBack(); curScreen = SCR_HOME; return; }
  if (qv.answered) {
    if ((now - qv.answeredAt >= 800) || input.justPressed(BTN_A)) {
      if (!rescue.active) {
        setPetAnim(ANIM_HAPPY, 3000);
        setSpeech("小喵跳出纸箱啦!", 3500);
        flushDirtySaves(now);
        curScreen = SCR_HOME;
      } else {
        buildCrossQuestionForWord(rescue.words[rescue.step], Q_EN_TO_CN, wpRng, now);
      }
    }
    return;
  }
  bool wobble = false;
  int8_t dir = pollQuizSlot(now, wobble);
  if (wobble) { juice.triggerWobble(now); sfx.playWobble(); return; }
  if (dir >= 0 && dir < 4) {
    qv.answered = true; qv.chosenSlot = dir; qv.answeredAt = now;
    qv.wasCorrect = (dir == qv.correctSlot);
    const char* doneMsg = rescue.submitAnswer(engine, qv.wasCorrect);
    if (qv.wasCorrect) sfx.playCorrect(); else sfx.playDontKnow();
    if (doneMsg) { sfx.playChest(); storage.markDirty(); }
  }
}

void handleBoss(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack(); gp3.exitBoss(engine, boss); flushDirtySaves(now); curScreen = SCR_HOME; return;
  }

  // Live 50ms light-sensor dodge polling during Boss charge!
  const bool manualDodge = input.justPressed(BTN_A) && gp3.triggerManualDodge(engine, boss, now);
  if (manualDodge || gp3.updateLightDodge(engine, boss, sensorLight, now)) {
    bossDodgeFxUntil = now + 1100;
    sfx.playSelect();
    storage.markDirty();
  }
  if (manualDodge) return;

  if (boss.phase == BossPhase::BOSS_LOST) {
    sfx.playWrong();
    setSpeech("魔王太强了,再来!", 3000);
    flushDirtySaves(now);
    curScreen = SCR_HOME;
    return;
  }

  if (qv.answered) {
    if ((now - qv.answeredAt >= 750) || input.justPressed(BTN_A)) {
      if (boss.phase == BossPhase::BOSS_WON) {
        uint8_t drop = gp3.claimBossChest(engine, boss, wpRng);
        if (drop & GameplayV3::CHEST_DECO_FLAG) setSpeech("击败魔王!得限定摆件!", 4000);
        else if (drop > 0) { char b[36]; snprintf(b, sizeof(b), "击败魔王!宝箱+%u鱼!", drop); setSpeech(b, 4000); }
        else setSpeech("魔王练手通关!", 3000);
        sfx.playChest();
        setPetAnim(ANIM_HAPPY, 3000);
        gp3Dirty = true;
        storage.markDirty();
        flushDirtySaves(now);
        curScreen = SCR_HOME;
      } else {
        buildCrossQuestionForWord(boss.currentWord(), (boss.bossHp <= 2) ? Q_FILL_BLANK : Q_EN_TO_CN, wpRng, now);
      }
    }
    return;
  }

  bool wobble = false;
  int8_t dir = pollQuizSlot(now, wobble);
  if (wobble) { juice.triggerWobble(now); sfx.playWobble(); return; }
  if (dir >= 0 && dir < 4) {
    qv.answered = true; qv.chosenSlot = dir; qv.answeredAt = now;
    qv.wasCorrect = (dir == qv.correctSlot);
    if (qv.wasCorrect) {
      qv.monsterHurt = true;
      juice.triggerHit(80, 60, 1, 3, true, now);
      sfx.playMonsterDefeat();
    } else {
      juice.triggerMiss(now);
      sfx.playWrong();
    }
    gp3.submitBossAnswer(engine, boss, qv.wasCorrect, now);
    gp3Dirty = true;
    storage.markDirty();
  }
}

void handleTrueFalse(uint32_t now) {
  if (input.justPressed(BTN_B)) { sfx.playBack(); curScreen = SCR_HOME; return; }
  if (sprint.finished) {
    if (input.justPressed(BTN_A)) { sfx.playSelect(); curScreen = SCR_HOME; }
    return;
  }
  if (now >= sprint.endAtMs) {
    sprint.finished = true;
    if (sprint.score > gp3.v35.bestSprintScore) {
      gp3.v35.bestSprintScore = sprint.score;
      v35Dirty = true;
    }
    sprint.fishEarned = grantMiniFish(sprint.score / 3, now);
    sfx.playChest();
    if (!sprint.fishEarned) flushDirtySaves(now);
    return;
  }
  if (sprint.answered) {
    if (now - sprint.answeredAt >= 320) nextTrueFalse(now);
    return;
  }
  bool wobble = false;
  int8_t dir = input.pollCrossSubmit(now, wobble);
  if (dir == SLOT_LEFT || dir == SLOT_RIGHT) {
    sprint.answered = true;
    sprint.answeredAt = now;
    sprint.total++;
    sprint.wasCorrect = sprint.puzzle.correctTap(static_cast<uint8_t>(dir));
    if (sprint.wasCorrect) {
      sprint.score++; sprint.combo++;
      sfx.playComboStep(sprint.combo);
    } else {
      sprint.combo = 0;
      engine.markFlashcardKnown(sprint.puzzle.wordIdx);
      storage.markDirty();
      juice.triggerMiss(now);
      sfx.playWrong();
    }
  }
}

void handleSyllable(uint32_t now) {
  if (input.justPressed(BTN_B)) { sfx.playBack(); curScreen = SCR_HOME; return; }
  if (syl.wrongFlash && now >= syl.flashUntil) syl.wrongFlash = false;
  if (syl.solved) {
    if (now >= syl.flashUntil || input.justPressed(BTN_A)) nextSyllableWord(now);
    return;
  }
  if (input.justPressed(BTN_A)) { syl.puzzle.undo(); sfx.playMove(); return; }
  bool wobble = false;
  int8_t dir = input.pollCrossSubmit(now, wobble);
  if (wobble) { juice.triggerWobble(now); sfx.playWobble(); return; }
  if (dir == SLOT_UP || dir == SLOT_LEFT || dir == SLOT_RIGHT) {
    if (syl.puzzle.tap(static_cast<uint8_t>(dir))) {
      sfx.playComboStep(syl.puzzle.step);
      if (syl.puzzle.complete()) {
        syl.solved = true;
        syl.cleared++;
        syl.flashUntil = now + 700;
        if (syl.cleared > gp3.v35.bestSyllableCleared) {
          gp3.v35.bestSyllableCleared = syl.cleared;
          v35Dirty = true;
        }
        if (syl.cleared % 3 == 0) grantMiniFish(1, now);
        sfx.playMonsterDefeat();
      }
    } else {
      engine.markFlashcardKnown(syl.wordIdx);
      storage.markDirty();
      syl.wrongFlash = true;
      syl.flashUntil = now + 350;
      juice.triggerMiss(now);
      sfx.playWrong();
    }
  }
}

void handleShop(uint32_t now) {
  if (input.justPressed(BTN_B)) { sfx.playBack(); flushDirtySaves(now); curScreen = SCR_HOME; return; }
  if (input.justPressed(BTN_LEFT) || input.justPressed(BTN_RIGHT)) { shopTab = 1 - shopTab; shopIdx = 0; sfx.playMove(); return; }
  const int count = shopTab == 0 ? 5 : 4;
  if (input.justPressed(BTN_UP))   { shopIdx = (shopIdx + count - 1) % count; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { shopIdx = (shopIdx + 1) % count; sfx.playMove(); }

  if (input.justPressed(BTN_A)) {
    if (shopTab == 0) {
      if (shopIdx == 0) {
        if (now - lastPetHeadMs >= 8000) { lastPetHeadMs = now; engine.pet.mood = min<int>(100, engine.pet.mood + 8); storage.markDirty(); }
        sfx.playPurr(); setPetAnim(ANIM_HAPPY, 1800); setSpeech("呼噜呼噜~", 2000);
        for (int i = 0; i < 3; ++i) spawnParticle(80, 38, 0);
      } else if (shopIdx == 1 && engine.pet.fish >= 2) {
        engine.pet.fish -= 2; engine.pet.hunger = min<int>(100, engine.pet.hunger + 25); engine.pet.mood = min<int>(100, engine.pet.mood + 5);
        sfx.playEat(); setPetAnim(ANIM_EAT, 2000); setSpeech("好吃喵!", 2200); storage.markDirty();
      } else if (shopIdx == 2 && engine.pet.fish >= 5) {
        engine.pet.fish -= 5; engine.pet.hunger = min<int>(100, engine.pet.hunger + 45); engine.pet.mood = min<int>(100, engine.pet.mood + 15);
        sfx.playEat(); setPetAnim(ANIM_EAT, 2000); setSpeech("暖暖热牛奶!", 2200); storage.markDirty();
      } else if (shopIdx == 3 && engine.pet.fish >= 10) {
        engine.pet.fish -= 10; engine.pet.hunger = 100; engine.pet.mood = 100; engine.pet.exp += 25;
        sfx.playChest(); setPetAnim(ANIM_HAPPY, 2400); setSpeech("豪华大餐喵!", 2400); storage.markDirty();
      } else if (shopIdx == 4 && gp3.buyStreakShield(engine)) {
        sfx.playChest(); setSpeech("获得补签护盾!", 2200);
        v35Dirty = true;
        storage.markDirty();
        flushAllSaves(now, true);
      } else if (shopIdx == 4 && gp3.v35.streakShields >= GameplayV3::MAX_SHIELDS) {
        sfx.playWrong(); setSpeech("护盾已满!", 2200);
      } else {
        sfx.playWrong(); setSpeech("鱼干不足,去远征!", 2200);
      }
    } else {
      bool bought = false;
      if (gp3.buyOrToggleDeco(engine, static_cast<uint8_t>(shopIdx), bought)) {
        if (bought) { sfx.playChest(); setSpeech("新家具摆好啦!", 2500); }
        else { sfx.playSelect(); setSpeech("已切换摆放!", 1800); }
        gp3Dirty = true;
        storage.markDirty();
        flushDirtySaves(now);
      } else {
        sfx.playWrong(); setSpeech("鱼干不足!", 2000);
      }
    }
  }
}

void handleStats(uint32_t now) {
  if (input.justPressed(BTN_B)) { sfx.playBack(); flushDirtySaves(now); curScreen = SCR_HOME; return; }
  if (input.justPressed(BTN_LEFT))  { statsPage = (statsPage + 2) % 3; sfx.playMove(); return; }
  if (input.justPressed(BTN_RIGHT)) { statsPage = (statsPage + 1) % 3; sfx.playMove(); return; }

  if (statsPage == 1) {
    if (input.justPressed(BTN_UP))   { if (codexCursor > 0) codexCursor--; else codexCursor = 999; sfx.playMove(); }
    if (input.justPressed(BTN_DOWN)) { codexCursor++; sfx.playMove(); }
    return;
  }
  if (statsPage != 2) return;

  if (input.justPressed(BTN_UP))   { menuIdx = (menuIdx + MENU_CNT - 1) % MENU_CNT; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { menuIdx = (menuIdx + 1) % MENU_CNT; sfx.playMove(); }

  if (input.justPressed(BTN_A)) {
    if (menuIdx == 0) {
      engine.cfg.sound = engine.cfg.sound ? 0 : 1;
      sfx.enabled = (engine.cfg.sound != 0);
      if (sfx.enabled) sfx.playSelect();
      storage.markDirty();
      flushDirtySaves(now);
    } else if (menuIdx == 1) {
      if (cycleInstalledPack(now)) {
        sfx.playChest();
        char msg[40];
        snprintf(msg, sizeof(msg), "已切:%s", vocab.packName);
        setSpeech(msg, 3000);
      } else {
        sfx.playWobble();
      }
    } else {
      sfx.playSelect();
      if (menuIdx == 2) beginBossBattle(now);
      else if (menuIdx == 3) beginTrueFalseSprint(now);
      else if (menuIdx == 4) beginSyllablePractice(now);
      else if (menuIdx == 5) beginWifiPortal();
      else if (menuIdx == 6) beginMultiplayer(now);
      else if (menuIdx == 7) beginFreePractice(false, now);
      else if (menuIdx == 8) beginFreePractice(true, now);
      else if (menuIdx == 9) enterScreensaver(now);
      else if (menuIdx == 10) {
        const uint8_t old = engine.cfg.newPerDay;
        engine.cfg.newPerDay = old == 5 || old == 10 || old == 15 ? old + 5 : 5;
        storage.markDirty();
        flushDirtySaves(now);
      } else if (menuIdx == 11) {
        lightCalStep = 0;
        curScreen = SCR_SENSOR_CAL;
        updateSensors(now, false, true);
      }
    }
  }

  if (menuIdx == MENU_CNT - 1 && input.isDown(BTN_A) && input.heldMs(BTN_A, now) >= 1500) {
    engine.reset(vocab.wordCount);
    engine.cfg.activePack = vocab.activePackId;
    gp3.save = {};
    gp3.v35 = {};
    v35Dirty = true;
    epochSyncedThisBoot = false;
    refreshShelfEvolution();
    gp3Dirty = true;
    sfx.enabled = true;
    flushAllSaves(now, true);
    sfx.playBack();
    setSpeech("已重置存档!", 2500);
    curScreen = SCR_HOME;
  }
}

void handleSensorCal(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    curScreen = SCR_STATS;
    return;
  }
  if (!input.justPressed(BTN_A)) return;
  if (lightCalStep == 4) {
    flushAllSaves(now, true);
    if (!v35Dirty) lightCalStep = 3;
    return;
  }
  const uint16_t sample = analogRead(PIN_LIGHT_ADC);
  if (lightCalStep != 1) {
    lightCalBright = sample;
    lightCalStep = 1;
    sfx.playSelect();
    return;
  }
  if (abs(int{sample} - lightCalBright) < 40) {
    lightCalStep = 2;
    sfx.playWrong();
    return;
  }
  gp3.v35.lightBrightAdc = lightCalBright;
  gp3.v35.lightDarkAdc = sample;
  gp3.v35.lightCalibrated = true;
  v35Dirty = true;
  flushAllSaves(now, true);
  lightCalStep = v35Dirty ? 4 : 3;
  sfx.playSelect();
}

void handleWifi(uint32_t now) {
  wifiPortal.loop();
  if (input.justPressed(BTN_B)) {
    wifiPortal.stop();
    sfx.playBack();
    flushDirtySaves(now);
    curScreen = SCR_HOME;
  }
}

void handleMulti(uint32_t now) {
  multi.sendBeacon(now);
  if (ms.invitePending && now - ms.inviteSentAt >= 5000) ms.invitePending = false;
  EspNowEvent ev{};
  while (multi.popEvent(ev)) {
    if (ev.packet.type == PKT_DUEL_INVITE && ms.mode == MULTI_LOBBY) {
      if (ms.invitePending && multi.localWinsTie()) continue;
      multi.sendDuelAccept(ev.packet.duelSeed);
      startDuelWithSeed(ev.packet.duelSeed, ev.packet.packCrc, now);
    } else if (ev.packet.type == PKT_DUEL_ACCEPT && ms.mode == MULTI_LOBBY &&
               ms.invitePending && ev.packet.duelSeed == ms.seed) {
      startDuelWithSeed(ev.packet.duelSeed, ev.packet.packCrc, now);
    } else if (ev.packet.type == PKT_DUEL_ROUND_WIN && ms.mode == MULTI_DUEL &&
               ev.packet.duelSeed == ms.seed && ev.packet.roundIdx == ms.round &&
               ev.packet.answerMs < DUEL_ANSWER_MS) {
      ms.peerAnswerMs = min(ms.peerAnswerMs, uint16_t{ev.packet.answerMs});
      if (ms.myAnswerMs == UINT16_MAX) {
        snprintf(qv.statusMsg, sizeof(qv.statusMsg), "对手已答对!");
        qv.statusCol = Col::ORANGE;
      }
    } else if (ev.packet.type == PKT_VISIT_GIFT) {
      friendActive = true;
      friendStage = ev.packet.stage;
      friendBranch = ev.packet.branch;
      friendUntilMs = now + 120000;
      const uint8_t granted = grantMiniFish(2, now);
      sfx.playChest();
      snprintf(ms.notice, sizeof(ms.notice), "好友串门! +%u鱼干!", granted);
    }
  }

  if (input.justPressed(BTN_B)) {
    multi.stop();
    sfx.playBack();
    flushDirtySaves(now);
    curScreen = SCR_HOME;
    return;
  }

  if (ms.mode == MULTI_LOBBY) {
    if (multi.peerFound()) {
      if (input.justPressed(BTN_A)) {
        if (!ms.invitePending) {
          ms.seed = wpRng();
          ms.invitePending = true;
          ms.inviteSentAt = now;
          multi.sendDuelInvite(ms.seed);
        }
      } else if (input.justPressed(BTN_RIGHT)) {
        multi.sendVisitGift(wpRng() % vocab.wordCount);
        sfx.playPurr();
        snprintf(ms.notice, sizeof(ms.notice), "已派小喵去串门!");
      }
    }
  } else if (ms.mode == MULTI_DUEL) {
    const uint32_t elapsed = now - qv.questionShownAt;
    if (elapsed >= DUEL_ANSWER_MS + DUEL_SETTLE_MS) {
      nextDuelRound(now);
      return;
    }
    if (qv.answered || elapsed >= DUEL_ANSWER_MS) return;
    bool wobble = false;
    int8_t dir = pollQuizSlot(now, wobble);
    if (dir >= 0 && dir < 4) {
      qv.answered = true; qv.chosenSlot = dir; qv.answeredAt = now;
      if (dir == qv.correctSlot) {
        ms.myAnswerMs = elapsed;
        qv.wasCorrect = true;
        multi.sendDuelRoundWin(ms.round, ms.myAnswerMs);
        snprintf(qv.statusMsg, sizeof(qv.statusMsg), "答对! 等待结算");
        qv.statusCol = Col::GREEN;
        sfx.playSelect();
      } else {
        qv.wasCorrect = false;
        snprintf(qv.statusMsg, sizeof(qv.statusMsg), "答错了!");
        qv.statusCol = Col::RED;
        juice.triggerMiss(now);
        sfx.playWrong();
      }
    }
  } else {
    if (input.justPressed(BTN_A)) { ms.mode = MULTI_LOBBY; sfx.playSelect(); }
  }
}

void handleCard(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack(); engine.cancelExpedition(); flushDirtySaves(now); curScreen = SCR_HOME; return;
  }
  const ExpeditionItem* item = engine.currentItem();
  if (!item) { curScreen = SCR_HOME; return; }
  if (!cardFlipped) {
    if (input.justPressed(BTN_A)) { cardFlipped = true; sfx.playSelect(); }
    else if (input.justPressed(BTN_UP) || input.justPressed(BTN_DOWN) || input.justPressed(BTN_RIGHT)) {
      sfx.playMove(); engine.advanceFlashcard();
      if (!engine.currentItem()) engine.startFlashcardDeck(vocab.wordCount, wpRng);
    }
  } else {
    if (input.justPressed(BTN_A) || input.justPressed(BTN_LEFT)) {
      engine.markFlashcardKnown(item->wordIdx);
      storage.markDirty(); sfx.playCorrect();
      engine.advanceFlashcard();
      if (!engine.currentItem()) engine.startFlashcardDeck(vocab.wordCount, wpRng);
      cardFlipped = false;
    } else if (input.justPressed(BTN_RIGHT) || input.justPressed(BTN_DOWN)) {
      sfx.playMove(); engine.advanceFlashcard();
      if (!engine.currentItem()) engine.startFlashcardDeck(vocab.wordCount, wpRng);
      cardFlipped = false;
    }
  }
}

void handleSummary(uint32_t now) {
  if (input.justPressed(BTN_A) || input.justPressed(BTN_B)) {
    sfx.playSelect(); setPetAnim(ANIM_HAPPY, 2500); setSpeech("远征辛苦啦喵!", 3000); curScreen = SCR_HOME;
  }
}

void handleEvolve(uint32_t now) {
  if ((now - evolveStartMs > 1200) && (input.justPressed(BTN_A) || input.justPressed(BTN_B))) {
    sfx.playSelect();
    if (evolveReturnScreen == SCR_QUIZ) prepareCurrentQuestion(now);
    else curScreen = evolveReturnScreen;
  }
}

void handleScreensaver(uint32_t now) {
  for (uint8_t b = 0; b < BTN_COUNT; ++b) {
    if (input.justPressed(b)) { exitScreensaver(); return; }
  }
  if (juice.screensaverFrameDue(now)) {
    juice.drawScreensaver(disp, engine.pet.stage, now);
    disp.show();
  }
}

// ---------------- Main Setup & Loop ----------------
void setup() {
  new (engineMem) WordPetEngine();
  new (storageMem) StorageV2();
  new (multiMem) EspNowMulti();
  Serial.setRxBufferSize(1024);
  Serial.begin(115200);
  delay(80);
  WiFi.mode(WIFI_OFF); // Stay completely offline until user enters Wi-Fi / ESP-NOW!
  Serial.println("\n[WordPet v3.5] Booting Xueersi XiaoMiao ESP32...");

  input.begin(millis());
  initSensors();
  sfx.begin();
  disp.begin();

  // Mount LittleFS and load whichever vocab pack (0..3) was persisted in NVS BEFORE loading word states!
  storage.begin();
  const uint8_t savedPack = storage.savedActivePack();
  if (savedPack >= 1 && savedPack <= 3 && vocab.hasCustomPack(savedPack) && vocab.loadFromLittleFS(savedPack)) {
    // Loaded persisted custom pack cleanly!
  } else {
    vocab.useBuiltIn();
  }

  bool loaded = storage.load(engine, vocab.wordCount, vocab.packCrc, millis(), vocab.activePackId);
  if (!loaded) {
    engine.reset(vocab.wordCount);
    engine.cfg.activePack = vocab.activePackId;
    storage.flush(engine, vocab.packCrc, millis(), true);
  }
  gp3.load();
  gp3.loadV35();
  loadShelfEvolution();
  dayLog.loadFromFile();

  bool advancedDay = engine.onColdBoot();
  if (advancedDay) {
    finishStudyDayAdvance(true);
    gp3.shouldEnterBox(engine, 0);
    flushAllSaves(millis(), true);
    char msg[40];
    snprintf(msg, sizeof(msg), "第%u天! 黄金远征x2", engine.day.studyDay);
    setSpeech(msg, 4500);
  } else {
    gp3.shouldEnterBox(engine, 0);
    flushDirtySaves(millis());
  }
  sfx.enabled = (engine.cfg.sound != 0);
  initCompanionHooks();

  // Splash
  disp.clear(Col::PANEL_BG);
  drawPetWithBranch(disp, 80, 66, engine.pet.stage, engine.pet.branch, ANIM_HAPPY, millis(), 2);
  disp.drawTextCentered(74, "词宠 WordPet v3.5", Col::YELLOW);
  disp.drawTextCentered(94, "GB2312·Boss·双机联机", Col::CYAN);
  disp.show();
  sfx.playBoot();

  uint32_t t0 = millis();
  while (millis() - t0 < 950) { sfx.update(); delay(10); }
  lastUptimeTickMs = millis();

  Serial.printf("[WordPet v3.5] Ready! Rst:%d Heap:%u StackFree:%u Day:%u Stage:%u Branch:%u Fish:%u Pack:%s(%u) Font:%u\n",
                static_cast<int>(esp_reset_reason()),
                static_cast<unsigned>(ESP.getFreeHeap()),
                static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                engine.day.studyDay, engine.pet.stage, engine.pet.branch, engine.pet.fish,
                vocab.packName, vocab.wordCount, CN_FONT_COUNT);
  while (Serial.available()) Serial.read(); // flush any USB reset glitch bytes
}

void loop() {
  uint32_t now = millis();
  input.update(now);
  sfx.update();

  // Always-on zero-cost WebSerial companion listener (active even in screensaver!)
  companion.pollSerial(Serial);
  now = millis();

  if (now - lastUptimeTickMs >= 60000) {
    lastUptimeTickMs += 60000;
    bool advanced = false;
    if (epochSyncedThisBoot) {
      advanced = checkCalendarDay(now);
    } else if (engine.tickUptime(60)) {
      finishStudyDayAdvance(true);
      advanced = true;
    }
    if (advanced) {
      gp3.shouldEnterBox(engine, currentEpoch(now));
      flushAllSaves(now, true);
    }
  }
  flushAllSaves(now, false);

  if (curScreen == SCR_SCREENSAVER) {
    handleScreensaver(now);
    delay(40);
    return;
  }

  updateSensors(now, curScreen == SCR_BOSS, curScreen == SCR_SENSOR_CAL);
  updateParticles(now);
  juice.update(now, disp);

  switch (curScreen) {
    case SCR_HOME:      handleHome(now);      renderHome(now);      break;
    case SCR_NEW_INTRO: handleNewIntro(now);  renderNewIntro(now);  break;
    case SCR_QUIZ:      handleQuiz(now);      renderQuiz(now);      break;
    case SCR_SUMMARY:   handleSummary(now);   renderSummary(now);   break;
    case SCR_CARD:      handleCard(now);      renderCard(now);      break;
    case SCR_SHOP:      handleShop(now);      renderShop(now);      break;
    case SCR_STATS:     handleStats(now);     renderStats(now);     break;
    case SCR_EVOLVE:    handleEvolve(now);    renderEvolve(now);    break;
    case SCR_RESCUE:    handleRescue(now);    renderRescue(now);    break;
    case SCR_BOSS:      handleBoss(now);      renderBoss(now);      break;
    case SCR_TRUEFALSE: handleTrueFalse(now); renderTrueFalse(now); break;
    case SCR_SYLLABLE:  handleSyllable(now);  renderSyllable(now);  break;
    case SCR_WIFI:      handleWifi(now);      renderWifi(now);      break;
    case SCR_MULTI:     handleMulti(now);     renderMulti(now);     break;
    case SCR_SENSOR_CAL: handleSensorCal(now); renderSensorCal();    break;
    default: break;
  }

  disp.setOffset(0, 0);
  disp.show();
  delay(22);
}
