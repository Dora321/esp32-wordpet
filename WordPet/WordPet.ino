#include <Arduino.h>
#include <esp_mac.h>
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
#include "flow_v40.h"
#include "summary_flow.h"
#include "storage_v2.h"
#include "gameplay_v3.h"
#include "light_touch.h"
#include "backup_v3.h"
#include "companion_proto.h"
#include "wifi_portal.h"
#include "espnow_multi.h"
#include "csv_escape.h"
#include "commercial_v40.h"

// Double Arduino loopTask stack from 8KB to 16KB to keep LittleFS/NVS/WiFi/WebServer headroom safe.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// ---------------- Hardware Sensors (Xueersi XiaoMiao ESP32) ----------------
constexpr int PIN_LIGHT_ADC = 36;
constexpr int PIN_TEMP_ADC  = 39;

static int      sensorLight  = 2000;
static int      sensorTempAdc = 0;
static float    sensorTempC  = NAN;
static bool     sensorTempValid = false;
static bool     isNightMode  = false;
static uint32_t lastLightMs = 0, lastSlowSensorMs = 0, lightSampleSeq = 0;
static uint16_t sensorLightMv = 0, sensorTempMv = 0;
static uint16_t lightCalBright = 0;
static uint8_t  lightCalStep = 0;
static bool     epochSyncedThisBoot = false;
static GameplayV3 gp3;
static LightTouchDetector lightTouch;
static LightNightDebounce lightNight;
static WarmthDetector warmth;

uint32_t currentEpoch(uint32_t nowMs);
int16_t currentTimezone();
bool lightTouchHomeActive();
bool summaryHighFiveActive();
void handleLightTouchSample(int darkness, uint32_t now);
void handleWarmthSample(uint32_t now);

void initSensors() {
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
}

void updateSensors(uint32_t now, bool fastLight, bool diagnostics) {
  if (now - lastLightMs >= (fastLight ? 50u : 800u)) {
    lastLightMs = now;
    int lSum = 0;
    for (int i = 0; i < 4; ++i) lSum += analogRead(PIN_LIGHT_ADC);
    sensorLight = lSum / 4;
    ++lightSampleSeq;
    const int darkness = gp3.normalizedLightDarkness(sensorLight);
    if (!epochSyncedThisBoot) lightNight.observe(darkness, now);
    if (lightTouchHomeActive() || summaryHighFiveActive()) handleLightTouchSample(darkness, now);
  }

  if (now - lastSlowSensorMs < 800) return;
  lastSlowSensorMs = now;
  if (epochSyncedThisBoot) {
    const int32_t localMinutes = static_cast<int32_t>(currentEpoch(now) / 60) + currentTimezone();
    const int minute = (localMinutes % 1440 + 1440) % 1440;
    isNightMode = minute >= 22 * 60 || minute < 6 * 60;
    lightNight.reset();
  } else {
    const bool covering = lightTouchHomeActive() && lightTouch.isCovering(now);
    isNightMode = lightNight.nightMode(isNightMode, covering, now);
  }

  int tSum = 0;
  for (int i = 0; i < 4; ++i) tSum += analogRead(PIN_TEMP_ADC);
  sensorTempAdc = tSum / 4;
  if (diagnostics) {
    sensorLightMv = analogReadMilliVolts(PIN_LIGHT_ADC);
    sensorTempMv = analogReadMilliVolts(PIN_TEMP_ADC);
  }
  const bool wasTempValid = sensorTempValid;
  sensorTempValid = false;
  if (sensorTempAdc > 50 && sensorTempAdc < 4045) {
    float v = sensorTempAdc * (3.3f / 4095.0f);
    float r = 10000.0f * v / (3.3f - v);
    float temp = 1.0f / (logf(r / 10000.0f) / 3950.0f + 1.0f / 298.15f) - 273.15f;
    if (temp >= -20.0f && temp <= 80.0f) {
      sensorTempValid = true;
      sensorTempC = wasTempValid ? sensorTempC * 0.7f + temp * 0.3f : temp;
    }
  }
  if (!sensorTempValid) sensorTempC = NAN;
  handleWarmthSample(now);
}

// ---------------- Core Subsystems ----------------
static DisplayST7735  disp;
static SoundEngine    sfx;
static InputV2        input;
static JuiceEngine    juice;
static VocabProvider  vocab;
static DeskScreensaver deskSaver;
static VocabView       deskWord{};
static uint32_t        deskPackCrc = 0;
static uint8_t         deskPackId = 0;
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
  SCR_SENSOR_CAL,
  SCR_CHARM,
  SCR_ONBOARD,
  SCR_PRACTICE,
  SCR_ABOUT,
  SCR_FACTORY_QA,
  SCR_RESET_CONFIRM
};
void cleanupExitedScreen(ScreenId previous);
void enterAbout(ScreenId returnScreen);

namespace CommercialCol {
  constexpr uint16_t BG     = Col::PANEL_BG;
  constexpr uint16_t BAR    = rgb565(18, 23, 38);
  constexpr uint16_t CARD   = Col::PANEL_CARD;
  constexpr uint16_t SEL    = Col::PANEL_SEL;
  constexpr uint16_t INK    = Col::CREAM;
  constexpr uint16_t MUTED  = Col::WARM_GRAY;
  constexpr uint16_t ACCENT = Col::GOLD;
  constexpr uint16_t PASS   = Col::GREEN;
  constexpr uint16_t WARN   = Col::RED;
}

static ScreenId curScreen        = SCR_HOME;
static int      homeTab          = 0; // 学习、练习、小屋、档案
static int      shopTab          = 0; // 0=零食, 1=房间装扮
static int      shopIdx          = 0;
static int      statsPage        = 0; // 任务、成长与词盒、图鉴、设置
static int      codexCursor      = 0;
static uint8_t  codexTab         = 0;
static int      menuIdx          = 0;
static uint8_t  practiceIdx      = 0;
static wp_commercial::ConfigSaveV40 c40;
static bool c40Dirty = false;
static bool c40SeedRequired = false;
static uint8_t onboardStep = 0, onboardPace = 1, onboardName = 0;
static bool onboardSaveFailed = false;
static ScreenId aboutReturnScreen = SCR_STATS;
static bool aboutReady = false, aboutChord = false;
static bool aboutAPending = false, aboutBPending = false;
static bool deviceMacValid = false;
static uint8_t deviceMac[6]{};
static uint8_t qaStep = 0, qaKeys = 0, qaTones = 0;
static uint32_t qaToneAt = 0;
static bool qaReady = false, qaBuzzerOk = false, qaBuzzerRunning = false;
static wp_commercial::ResetConfirmation resetConfirmation;

static PetMoodAnim petAnim       = ANIM_IDLE;
static uint32_t    petAnimUntil  = 0;
static uint32_t    lastPetHeadMs = 0;
static uint32_t    lightFeedbackUntil = 0;
static uint32_t    lastBubbleMs  = 0;
static uint32_t    lastUptimeTickMs = 0;
static char        speechText[48] = "出发每日远征吧!";
static uint32_t    speechUntil    = 0;
static bool        gp3Dirty       = false;
static bool        v35Dirty       = false;
static bool        g35Dirty       = false;
static GrowthSaveV36 g35;
static RewardSaveV37 r37;
static bool r37Dirty = false;
static wp_rewards::RoundBuff roundBuff;
static wp_rewards::TreasureTargets treasureTargets;
static uint16_t dailySummaryDay = 0;
static bool summaryWasDaily = true;
static bool summaryWrongOnly = false;
static uint8_t postBoxContinue = POST_BOX_NONE;
static bool boxPlaying = false;
static uint32_t boxStartMs = 0;
static wp_rewards::BoxResult boxResult;
static wp_growth::ShelfStats shelf[TOTAL_PACK_SLOTS];
static uint32_t roundStartGp = 0, summaryStartMs = 0, questToastUntil = 0;
static uint16_t roundNewShiny = 0, roundNewLegendary = 0;
static bool perfectToast = false;
static uint8_t questToastFish = 0;
static uint8_t summaryStage = 0, roundStartEgg = 0;
static RoundCharmState roundCharm;
static RoundCharm charmChoices[3];
static uint16_t nemesisWordIdx = UINT16_MAX;
static uint16_t roundFastCrits = 0, roundStartTreasures = 0;
static uint64_t roundAnswerMs = 0;
static uint32_t summaryHighFiveMs = 0;
static uint8_t roundStartIslands = 0, roundEndIslands = 0;
static SummaryGrade roundGrade = GRADE_B;
static bool summaryStamped = false, summaryHighFiveDone = false;
static constexpr const char* QUEST_NAMES[] = {
  "完成1轮远征", "5连击", "本轮正确率>=90%", "复仇击杀2只", "填空答对3词", "2秒内快答5题",
  "摸摸小喵", "喂一次零食", "玩1局小游戏", "闪卡复习3词", "查看怪兽图鉴"
};
static uint32_t    saveRetryAfterMs = 0;
static bool        storageReadOnly = false;
static uint32_t    syncBootMillis = 0;

// Visiting friend kitty overlay on Home
static bool     friendActive = false;
static uint8_t  friendStage = 1, friendBranch = 0;
static uint32_t friendUntilMs = 0;

static constexpr uint32_t SCREENSAVER_IDLE_MS = 90000;
static uint32_t lastActiveMs = 0;

bool focusMode() { return (c40.flags & wp_commercial::FOCUS_MODE) != 0; }

const char* petName() { return wp_commercial::PET_NAMES[c40.petNameId]; }

uint8_t paceIndex(uint8_t pace) {
  for (uint8_t i = 0; i < wp_commercial::PACE_COUNT; ++i) {
    if (wp_commercial::NEW_PER_DAY[i] == pace) return i;
  }
  return 1;
}

void enterAbout(ScreenId returnScreen) {
  aboutReturnScreen = returnScreen;
  aboutReady = false;
  curScreen = SCR_ABOUT;
}

uint32_t currentEpoch(uint32_t nowMs) {
  if (!epochSyncedThisBoot) return 0;
  return engine.day.lastSyncEpoch + (nowMs - syncBootMillis) / 1000u;
}

int16_t currentTimezone() { return engine.day.tzMin; }

void updateSlotStats(uint8_t slot, uint16_t count) {
  wp_storage_detail::syncLegacyShelfStats(gp3.v35, g35, slot, shelf[slot], count, v35Dirty, g35Dirty);
}

void updateActiveSlotBoxes() {
  auto& stats = shelf[vocab.activePackId];
  stats = {};
  for (uint16_t i = 0; i < engine.vocabCount; ++i) {
    const WordState& word = engine.words[i];
    stats.count(word.box, word.lapses, word.hist);
  }
  updateSlotStats(vocab.activePackId, engine.vocabCount);
}

void updateGrowthStage() {
  const uint8_t before = engine.pet.stage;
  wp_growth::evaluateStage(engine, g35);
  if (engine.pet.stage >= 3 && engine.pet.branch == BRANCH_NONE) {
    gp3.evaluateBranch(engine);
    storage.markDirty();
  }
  if (engine.pet.stage != before) storage.markDirty();
}

void loadShelfEvolution(bool existing = true, bool preserveStars = false) {
  VocabProvider other;
  other.useBuiltIn();
  const uint16_t savedStars = g35.starBits;
  const GameplaySaveV35 savedV35 = gp3.v35;
  for (uint8_t slot = 0; slot < TOTAL_PACK_SLOTS; ++slot) {
    if (slot == vocab.activePackId) {
      updateActiveSlotBoxes();
      continue;
    }
    shelf[slot] = {};
    if ((slot == 0 || other.loadFromLittleFS(slot)) &&
        storage.countSlotBoxes(slot, other.wordCount, other.packCrc, shelf[slot])) {
      updateSlotStats(slot, other.wordCount);
    } else {
      updateSlotStats(slot, 0);
    }
  }
  if (preserveStars) {
    g35.starBits = savedStars;
    gp3.v35 = savedV35;
  }
  if (!(g35.flags & wp_growth::MIGRATED)) {
    uint32_t gp = 0;
    uint16_t rare = 0, legendary = 0;
    for (const auto& slot : shelf) {
      gp += slot.gp;
      rare += slot.rare;
      legendary += slot.legendary;
    }
    wp_growth::migrate(engine, g35, gp, rare, legendary, existing);
    g35Dirty = true;
    storage.markDirty();
  }
  updateGrowthStage();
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
  static uint32_t previous = now;
  const float step = min<uint32_t>(now - previous, 100) / 42.0f;
  for (auto& particle : particles) {
    if (!particle.active) continue;
    if (now - particle.bornMs >= particle.lifeMs) {
      particle.active = false;
      continue;
    }
    if (static_cast<int32_t>(particle.bornMs - previous) > 0) continue;
    particle.x += particle.vx * step;
    particle.y += particle.vy * step;
  }
  previous = now;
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

bool beforeDeadline(uint32_t now, uint32_t deadline) {
  return deadline && static_cast<int32_t>(deadline - now) > 0;
}

uint32_t deadlineAfter(uint32_t now, uint32_t duration) {
  const uint32_t deadline = now + duration;
  return deadline ? deadline : 1;
}

void setSpeech(const char* txt, uint32_t durMs = 3000) {
  strncpy(speechText, txt, sizeof(speechText) - 1);
  speechText[sizeof(speechText) - 1] = '\0';
  speechUntil = deadlineAfter(millis(), durMs);
}

void setPetAnim(PetMoodAnim a, uint32_t durMs) {
  petAnim = a;
  petAnimUntil = deadlineAfter(millis(), durMs);
}

void trackQuest(wp_growth::QuestId id, uint8_t amount = 1, bool useMax = false) {
  const uint8_t shields = gp3.v35.streakShields;
  const uint8_t fishBefore = g35.fishToday;
  const auto result = wp_growth::progressQuest(engine, g35, gp3.v35.streakShields, id, amount, useMax);
  if (result == wp_growth::NO_CHANGE) return;
  g35Dirty = true;
  storage.markDirty();
  v35Dirty |= shields != gp3.v35.streakShields;
  if (result >= wp_growth::COMPLETE) {
    const uint32_t now = millis();
    if (!beforeDeadline(now, questToastUntil)) {
      perfectToast = false;
      questToastFish = 0;
    }
    perfectToast |= result == wp_growth::PERFECT;
    questToastFish += g35.fishToday - fishBefore;
    questToastUntil = deadlineAfter(now, 1700);
    sfx.playChest();
    for (uint8_t i = 0; i < (perfectToast ? 8 : 3); ++i) spawnParticle(80, 42, 1);
  }
}

void flushAllSaves(uint32_t now, bool force) {
  if (storageReadOnly) return;
  if (!force && saveRetryAfterMs && static_cast<int32_t>(now - saveRetryAfterMs) < 0) return;
  const bool needStorage = storage.shouldFlush(now, force);
  if (!needStorage && !v35Dirty && !g35Dirty && !gp3Dirty && !r37Dirty && !c40Dirty) return;
  if (!force && !needStorage && (!saveRetryAfterMs || storage.dirtyCount)) return;
  // Identify a fresh v4 device before its first legacy-format snapshot can be written.
  if (c40SeedRequired) {
    if (!wp_commercial::saveConfig(c40)) {
      saveRetryAfterMs = now + 15000;
      return;
    }
    c40SeedRequired = c40Dirty = false;
  }
  const uint32_t epoch = currentEpoch(now);
  gp3Dirty |= epoch > gp3.save.lastSeenEpoch;
  gp3.recordSeen(epoch);
  // Write the vault transfer marker before publishing the reduced wallet.
  if ((g35.flags & wp_growth::PENDING_VAULT_MIGRATION) && !wp_growth::saveGrowth(g35)) {
    saveRetryAfterMs = now + 15000;
    return;
  }
  // Save the reward claim bits before publishing the matching wallet and word progress.
  if (r37Dirty) {
    if (!wp_rewards::saveRewards(r37)) {
      saveRetryAfterMs = now + 15000;
      return;
    }
    r37Dirty = false;
  }
  if (needStorage && !storage.flush(engine, vocab.packCrc, now, force)) {
    saveRetryAfterMs = now + 15000;
    Serial.println("[WordPet] WARN: storage.flush failed, backing off 15s");
    return;
  }
  if (gp3Dirty && gp3.flush()) gp3Dirty = false;
  if (v35Dirty && gp3.flushV35()) v35Dirty = false;
  g35.flags &= ~wp_growth::PENDING_VAULT_MIGRATION;
  if (g35Dirty && wp_growth::saveGrowth(g35)) g35Dirty = false;
  if (c40Dirty && wp_commercial::saveConfig(c40)) c40Dirty = false;
  saveRetryAfterMs = (gp3Dirty || v35Dirty || g35Dirty || c40Dirty) ? now + 15000 : 0;
}

bool hasDirtySaves() {
  return storage.dirtyCount > 0 || gp3Dirty || v35Dirty || g35Dirty || r37Dirty || c40Dirty;
}

void flushDirtySaves(uint32_t now) {
  if (hasDirtySaves()) flushAllSaves(now, true);
}

void prepareRewardDay() {
  if (!wp_rewards::rollDay(r37, engine.day.studyDay)) return;
  r37Dirty = true;
  storage.markDirty();
}

void prepareGrowthDay() {
  if (g35.questDay == engine.day.studyDay) return;
  wp_growth::rollQuests(g35, engine.day.studyDay, gp3.v35.streakShields);
  g35Dirty = v35Dirty = true;
  storage.markDirty();
}

void finishStudyDayAdvance(bool offline) {
  prepareGrowthDay();
  prepareRewardDay();
  gp3.v35.dailyMiniFish = 0;
  gp3.v35.offlineDayAdvanced = offline;
  v35Dirty = true;
  if (engine.pet.branch == BRANCH_GUARDIAN) {
    engine.pet.hunger = min<int>(100, engine.pet.hunger + 10);
  }
  const uint8_t released = wp_growth::releaseVault(engine, g35);
  if (released) {
    char text[40];
    snprintf(text, sizeof(text), "储蓄罐释放+%u鱼!", released);
    setSpeech(text, 4500);
  }
  if ((curScreen == SCR_CHARM || curScreen == SCR_NEW_INTRO || curScreen == SCR_QUIZ) &&
      !engine.currentItem()) curScreen = SCR_HOME;
}

bool checkCalendarDay(uint32_t now) {
  const uint32_t previous = gp3.v35.lastAdvanceCalDay;
  const bool wasOffline = gp3.v35.offlineDayAdvanced;
  const bool advanced = gp3.advanceCalendarDay(engine, currentEpoch(now));
  if (advanced) {
    finishStudyDayAdvance(false);
    if (previous && gp3.v35.lastAdvanceCalDay - previous > 1 && !beforeDeadline(now, speechUntil)) {
      setSpeech("小喵想你了", 4000);
    }
    storage.markDirty();
  }
  v35Dirty |= gp3.v35.lastAdvanceCalDay != previous || gp3.v35.offlineDayAdvanced != wasOffline;
  return advanced;
}

uint8_t grantMiniFish(uint16_t amount) {
  const uint8_t granted = gp3.grantMiniFish(engine, g35, amount);
  if (granted) {
    g35Dirty = v35Dirty = true;
    storage.markDirty();
  }
  return granted;
}

void updateRewardUnlocks() {
  const uint8_t oldSkin = r37.skinOwned;
  const uint8_t oldFish = g35.fishToday;
  const bool backfill = !(r37.flags & wp_rewards::BACKFILLED);
  const uint8_t newBadges = wp_rewards::unlockBadges(r37, engine, g35, gp3.save.bossWins,
                                                    gp3.v35.bestSprintScore);
  wp_rewards::unlockSkins(r37, g35.companionDays);
  r37.flags |= wp_rewards::BACKFILLED;
  if (newBadges || backfill || r37.skinOwned != oldSkin) {
    r37Dirty = true;
    g35Dirty |= oldFish != g35.fishToday;
    storage.markDirty();
  }
  if (newBadges) {
    char message[30];
    snprintf(message, sizeof(message), backfill ? "补发%u枚徽章!" : "获得%u枚徽章!", newBadges);
    setSpeech(message, 4000);
  }
}

void checkPetGift() {
  static const char* const LINES[] = {
    "一起晒晒太阳吧", "送你一个小拥抱", "这是小喵的心意", "小喵给你留了座",
    "今天适合伸懒腰", "把好运分你一半", "有空一起看星星", "小喵送来好心情",
    "来听小喵打呼噜", "愿你有个好梦", "给你一颗小星星", "小喵陪你歇一会"
  };
  if (r37.dailyBits & wp_rewards::GIFT_CHECKED) return;
  const uint32_t chance = wpRng(), contents = wpRng();
  const auto gift = wp_rewards::checkGift(r37, chance, contents);
  r37Dirty = true;
  storage.markDirty();
  if (gift == wp_rewards::NO_GIFT) return;
  uint8_t fish = 0;
  if (gift == wp_rewards::GIFT_FISH) fish = wp_growth::grantDailyFish(engine, g35, 1 + wpRng() % 2);
  if (gift == wp_rewards::GIFT_SHARD) fish = wp_rewards::addShard(r37, engine, g35);
  g35Dirty |= fish != 0;
  const char* line = LINES[wpRng() % 12];
  char message[48];
  if (fish) snprintf(message, sizeof(message), "%s +%u鱼", line, fish);
  else if (gift == wp_rewards::GIFT_SHARD) snprintf(message, sizeof(message), "%s 碎片+1", line);
  else snprintf(message, sizeof(message), "%s", line);
  setSpeech(message, 5000);
  setPetAnim(ANIM_HAPPY, 2500);
  sfx.playChest();
  if (fish || gift == wp_rewards::GIFT_SHARD) spawnParticle(80, 50, fish ? 2 : 1);
}

void returnHomeFromExpedition(uint32_t now) {
  postBoxContinue = POST_BOX_NONE;
  if (summaryGiftPending(dailySummaryDay, engine.day.studyDay)) checkPetGift();
  flushDirtySaves(now);
  dailySummaryDay = 0;
  curScreen = SCR_HOME;
}

void showPettingFeedback(const char* message) {
  sfx.playPurr();
  setPetAnim(ANIM_HAPPY, 1800);
  setSpeech(message, 2000);
  for (uint8_t i = 0; i < 3; ++i) spawnParticle(80, 38, 0);
}

bool petKitty(uint32_t now, const char* message = "呼噜呼噜~") {
  if (lastPetHeadMs && now - lastPetHeadMs < 8000) return false;
  lastPetHeadMs = now ? now : 1;
  engine.pet.mood = min<int>(100, engine.pet.mood + 8);
  storage.markDirty();
  showPettingFeedback(message);
  trackQuest(wp_growth::PET);
  return true;
}

bool lightTouchHomeActive() {
  return curScreen == SCR_HOME && !boxPlaying && !(engine.pet.flags & PET_FLAG_IN_BOX) &&
         !(r37.flags & wp_rewards::LIGHT_TOUCH_OFF);
}

bool summaryHighFiveActive() {
  return curScreen == SCR_SUMMARY && !boxPlaying && !summaryHighFiveDone &&
         !(r37.flags & wp_rewards::LIGHT_TOUCH_OFF) &&
         (roundGrade == GRADE_S || (r37.treasureOwned & ~roundStartTreasures));
}

void handleLightTouchSample(int darkness, uint32_t now) {
  const auto event = lightTouch.update(sensorLight, darkness, now, lightSampleSeq);
  if (event == LIGHT_TOUCH_NONE) return;
  lastActiveMs = now;

  if (curScreen == SCR_SUMMARY) {
    if (event == LIGHT_TOUCH_PEEKABOO || event == LIGHT_TOUCH_RUB) {
      summaryHighFiveDone = true;
      summaryHighFiveMs = now;
      juice.triggerStarRain(now);
      sfx.playHighFive();
    }
    return;
  }

  const bool egg = engine.pet.stage == 0;
  const bool coolingDown = beforeDeadline(now, lightFeedbackUntil);
  if (event == LIGHT_TOUCH_RUB) {
    const char* message = egg ? "蛋蛋暖洋洋~" : "呼噜呼噜~好舒服!";
    if (!petKitty(now, message)) {
      if (coolingDown) return;
      showPettingFeedback(message);
    }
  } else if (event == LIGHT_TOUCH_PEEKABOO) {
    if (coolingDown) return;
    sfx.playSelect();
    if (!egg) setPetAnim(ANIM_HAPPY, 1600);
    setSpeech(egg ? "蛋晃了晃!" : "哇!找到你啦~", 2000);
    for (uint8_t i = 0; i < (egg ? 2 : 3); ++i) spawnParticle(80, 38, 1);
  } else {
    if (warmth.warmedThisCover()) return;
    sfx.playPurr();
    setPetAnim(ANIM_SLEEP, 2600);
    setSpeech("暖暖的好舒服~", 2600);
    for (uint8_t i = 0; i < 2; ++i) spawnParticle(80, 38, 0);
  }
  lightFeedbackUntil = deadlineAfter(now, 1200);
}

void handleWarmthSample(uint32_t now) {
  const bool covering = lightTouchHomeActive() && lightTouch.isCovering(now);
  if (!warmth.update(covering, sensorTempValid, sensorTempC, now)) return;
  const bool egg = engine.pet.stage == 0;
  setSpeech(egg ? "手心暖呼呼~" : "手心好暖喵~", 2200);
  if (!egg) {
    setPetAnim(ANIM_HAPPY, 2200);
    sfx.playPurr();
  }
  for (uint8_t i = 0; i < 3; ++i) spawnParticle(80, 38, egg ? 1 : 0);
  lightFeedbackUntil = deadlineAfter(now, 2200);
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
  bool         recallHidden = false;
  bool         recallHiddenUsed = false;
  bool         feverCorrect = false;
  bool         evolutionPending = false;
  int          listCursor = 0;

  bool         answered = false;
  bool         wasCorrect = false;
  bool         wasDontKnow = false;
  uint8_t      chosenSlot = 0, treasureBit = 0;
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
  wp_duel::RoundScore roundScores[wp_duel::ROUND_COUNT];
  bool      builtInDuel = false;
  bool      duelScored = false;
  uint8_t   fishEarned = 0;
  char      notice[36] = "正在搜索附近掌机...";
};
static MultiScreen ms;
static constexpr uint16_t DUEL_SETTLE_MS = 850;

// Evolution celebration
static uint8_t  evolveFromStage = 0, evolveToStage = 1;
static ScreenId evolveReturnScreen = SCR_HOME;
static uint32_t evolveStartMs = 0;
static bool     cardFlipped = false;

// ---------------- Cross-Layout Question Builder ----------------
static constexpr const char* LIST_QUIZ_HINT = "上下选 A确认 左不会";
static constexpr const char* CROSS_QUIZ_HINT = "方向选 A不会 B退";

void buildCrossQuestionForWord(uint16_t wordIdx, QuestionType qType, uint32_t (*rngFn)(), uint32_t now,
                               bool builtInOnly = false) {
  const auto getWord = [builtInOnly](uint16_t idx, VocabView& word) {
    return builtInOnly ? VocabProvider::getBuiltInWord(idx, word) : vocab.getWord(idx, word);
  };
  qv.recallHidden = false;
  qv.recallHiddenUsed = false;
  qv.feverCorrect = false;
  qv.evolutionPending = false;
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
  snprintf(qv.statusMsg, sizeof(qv.statusMsg), "%s", qv.fallbackList ? LIST_QUIZ_HINT : CROSS_QUIZ_HINT);
  input.lockCross(now, 250);
}

SummaryActionState computeSummaryActions();
static SummaryActionState cachedSummaryActions;
static uint16_t cachedSummaryDay = 0;

void enterSummary(uint32_t now) {
  summaryStartMs = now;
  const auto& summary = engine.summary;
  roundGrade = computeGrade(summary.answered, summary.correct, roundFastCrits,
                            summary.answered ? roundAnswerMs / summary.answered : 0,
                            roundCharm.charm == CHARM_TRIAL);
  roundEndIslands = IslandProgress::litCount(shelf[vocab.activePackId].box2);
  summaryStamped = false;
  summaryHighFiveDone = false;
  lightTouch.reset();
  cachedSummaryActions = computeSummaryActions();
  cachedSummaryDay = engine.day.studyDay;
  curScreen = SCR_SUMMARY;
}

void prepareCurrentQuestion(uint32_t now) {
  const ExpeditionItem* item = engine.currentItem();
  if (!item) {
    if (engine.expeditionFinished) enterSummary(now);
    else returnHomeFromExpedition(now);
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
  qv.treasureBit = engine.mode == WordPetEngine::DAILY_EXPEDITION && !item->isRequeue
      ? treasureTargets.at(engine.itemIndex, r37.dailyBits) : 0;
  buildCrossQuestionForWord(item->wordIdx, engine.currentQuestionType(), wpRng, now);
  qv.recallHidden = RecallMode::shouldHide(r37.flags & wp_rewards::RECALL_MODE_ON, item->isNew,
                                         engine.words[item->wordIdx].box, qv.qType);
  qv.recallHiddenUsed = qv.recallHidden;
}

// ---------------- Companion Protocol Hooks (WebSerial + SoftAP) ----------------
bool switchActivePack(uint8_t packId, uint32_t now, bool replacingPack) {
  if (storageReadOnly) return false;
  // Persist current book's progress to its own /state/p<old>.bin before switching!
  flushDirtySaves(now);
  if (hasDirtySaves()) return false;
  updateActiveSlotBoxes();
  const uint8_t oldPack = vocab.activePackId;
  const uint16_t oldCount = vocab.wordCount;
  const uint32_t oldCrc = vocab.packCrc;

  if (packId == 0) {
    vocab.useBuiltIn();
  } else {
    if (!vocab.loadFromLittleFS(packId)) return false;
  }
  if (vocab.activePackId == oldPack && vocab.wordCount == oldCount && vocab.packCrc == oldCrc) return true;

  PetSaveV2 keepPet = engine.pet;
  DaySaveV2 keepDay = engine.day;
  StatSaveV2 keepStat = engine.stat;
  CfgSaveV2 keepCfg = engine.cfg;
  keepCfg.activePack = vocab.activePackId;

  const LoadStatus status = storage.loadPackWords(engine, vocab.wordCount, vocab.packCrc,
                                                  vocab.activePackId, replacingPack);
  if (status == LOAD_OOM || status == LOAD_CORRUPT) {
    if (oldPack == 0) {
      vocab.useBuiltIn();
    } else if (!vocab.loadFromLittleFS(oldPack) || vocab.wordCount != oldCount || vocab.packCrc != oldCrc) {
      storageReadOnly = true;
      vocab.useBuiltIn();
      engine.reset(vocab.wordCount);
      curScreen = SCR_HOME;
    }
    return false;
  }
  // Always keep latest global pet/day/stat/cfg across book switches while retaining per-slot words!
  engine.pet = keepPet;
  engine.day = keepDay;
  engine.stat = keepStat;
  engine.cfg = keepCfg;
  engine.cancelExpedition();
  codexCursor = 0;
  dailySummaryDay = 0;
  postBoxContinue = POST_BOX_NONE;
  if (curScreen == SCR_QUIZ || curScreen == SCR_NEW_INTRO || curScreen == SCR_CARD || curScreen == SCR_CHARM ||
      curScreen == SCR_SUMMARY || curScreen == SCR_EVOLVE || curScreen == SCR_BOSS ||
      curScreen == SCR_RESCUE || curScreen == SCR_TRUEFALSE || curScreen == SCR_SYLLABLE ||
      curScreen == SCR_MULTI) {
    boss = {};
    curScreen = SCR_HOME;
  }
  updateActiveSlotBoxes();
  storage.markDirty();
  flushAllSaves(now, true);
  return true;
}

bool cycleInstalledPack(uint32_t now) {
  for (uint8_t step = 1; step < TOTAL_PACK_SLOTS; ++step) {
    const uint8_t cand = (vocab.activePackId + step) % TOTAL_PACK_SLOTS;
    if (cand == 0 || vocab.hasCustomPack(cand)) {
      return switchActivePack(cand, now, false);
    }
  }
  return false;
}

uint8_t shelfStars(uint8_t slot, uint16_t count) {
  return wp_storage_detail::legacyShelfSlot(slot)
      ? (g35.starBits >> (slot * 3)) & 7 : shelf[slot].stars(count);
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
  out.lastSyncEpoch = engine.day.lastSyncEpoch;
  out.deviceEpoch = currentEpoch(millis());
  out.tzMin = engine.day.tzMin;
  out.stage = engine.pet.stage;
  out.branch = engine.pet.branch;
  out.hunger = engine.pet.hunger;
  out.mood = engine.pet.mood;
  out.activePack = vocab.activePackId;
  out.newPerDay = engine.cfg.newPerDay;
  for (uint8_t id = 0; id < TOTAL_PACK_SLOTS; ++id) {
    auto& slot = out.slots[id];
    if (id == vocab.activePackId) {
      wp_vocab_detail::copyBuiltInString(slot.name, vocab.packName);
      slot.wordCount = vocab.wordCount;
    } else if (!id) {
      wp_vocab_detail::copyBuiltInString(slot.name, "内置600词");
      slot.wordCount = VOCAB_COUNT;
    } else {
      wp_vocab_detail::PackHeader header{};
      if (!vocab.customPackHeader(id, header)) continue;
      wp_vocab_detail::copyBuiltInString(slot.name, header.name);
      slot.wordCount = header.count;
    }
    out.packSlotMask |= 1u << id;
    if (wp_storage_detail::legacyShelfSlot(id)) out.packMask |= 1u << id;
    slot.stars = shelfStars(id, slot.wordCount);
  }
  out.decoOwned = gp3.save.decoOwned;
  out.decoEquipped = gp3.save.decoEquipped;
  out.bossWins = gp3.save.bossWins;
  for (uint16_t i = 0; i < vocab.wordCount; ++i) {
    const auto& word = engine.words[i];
    ++out.boxCounts[word.box];
    out.firstRoundSeen += word.box || word.lapses;
  }
  strncpy(out.packName, vocab.packName, sizeof(out.packName) - 1);
  out.tempC = sensorTempC;
  out.lightAdc = sensorLight;
}

uint8_t currentEggProgress();

bool hookGetProfile(void*, CompanionProfile& out) {
  out.gp = g35.gp;
  out.companionDays = g35.companionDays;
  out.perfectStreak = g35.perfectStreak;
  out.bestPerfectStreak = g35.bestPerfectStreak;
  out.shields = gp3.v35.streakShields;
  out.fishToday = g35.fishToday;
  out.fishVault = g35.fishVault;
  out.plaqueLevel = g35.plaqueLevel;
  out.eggProgress = currentEggProgress();
  out.starBits = g35.starBits;
  out.accOwned = g35.accessoryOwned;
  out.accEquip[0] = g35.equipped[0];
  out.accEquip[1] = g35.equipped[1];
  out.skinOwned = r37.skinOwned;
  out.skinEquipped = r37.skinEquipped;
  out.treasureOwned = r37.treasureOwned;
  out.badgeBits = r37.badgeBits;
  out.shards = r37.shards;
  out.dust = r37.dust;
  out.boxesPending = r37.boxesPending;
  out.boxesOpened = r37.boxesOpened;
  out.questBits = g35.questBits;
  out.lightTouchOn = (r37.flags & wp_rewards::LIGHT_TOUCH_OFF) == 0;
  out.recallOn = (r37.flags & wp_rewards::RECALL_MODE_ON) != 0;
  out.tempValid = sensorTempValid && isfinite(sensorTempC);
  out.tempC10 = out.tempValid ? static_cast<int16_t>(lroundf(sensorTempC * 10.0f)) : 0;
  return true;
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
  const bool advanced = checkCalendarDay(now);
  gp3.shouldEnterBox(engine, epoch);
  gp3.recordSeen(epoch);
  gp3Dirty = true;
  FestivalInfo fest = detectFestival(epoch, tzMin);
  if (fest.festival != FEST_NONE) {
    const uint32_t calDay = WordPetEngine::localStudyCalendarDay(epoch, tzMin);
    if (calDay > g35.festivalCalDay) {
      engine.grantBonusFish(fest.bonusFish);
      g35.festivalCalDay = calDay;
      g35Dirty = true;
    }
    if (!advanced || !beforeDeadline(now, speechUntil)) setSpeech(fest.title, 4500);
  } else if (!advanced || !beforeDeadline(now, speechUntil)) {
    setSpeech("时间已同步喵!", 2500);
  }
  flushAllSaves(now, true);
}

bool hookOnSelectPack(void*, uint8_t packId) {
  return switchActivePack(packId, millis(), false);
}

bool hookOnPackReady(void*, uint8_t packId, const char*) {
  bool ok = switchActivePack(packId, millis(), true);
  if (ok) {
    sfx.playChest();
    setSpeech("新词书导入成功!", 3500);
  }
  return ok;
}

bool hookOnDeletePack(void*, uint8_t packId) {
  if (storageReadOnly || !wp_vocab_detail::customId(packId)) return false;
  const uint32_t now = millis();
  if (engine.cfg.activePack == packId && !switchActivePack(0, now, false)) return false;
  if (!vocab.deleteCustomPack(packId)) return false;
  shelf[packId] = {};
  updateSlotStats(packId, 0);
  storage.markDirty();
  flushDirtySaves(now);
  return true;
}

void hookStreamCsv(void*, Print& out, bool includeIpa) {
  out.print(includeIpa ? "en,pos,cnShort,box,lapses,dueDay,ipa\r\n" :
                         "en,pos,cnShort,box,lapses,dueDay\r\n");
  VocabView w{};
  for (uint16_t i = 0; i < vocab.wordCount; ++i) {
    vocab.getWord(i, w);
    const WordState& ws = engine.words[i];
    writeCsvField(out, w.en);
    out.write(',');
    writeCsvField(out, w.pos);
    out.write(',');
    writeCsvField(out, w.cnShort);
    out.printf(",%u,%u,%u", ws.box, ws.lapses, ws.dueDay);
    if (includeIpa) {
      out.write(',');
      writeCsvField(out, w.ipa);
    }
    out.print("\r\n");
  }
}

size_t hookExportBackup(void*, uint8_t* out, size_t capacity) {
  const size_t fixed = wp_backup::backupSize(engine.vocabCount, 0, true, true);
  if (!out || capacity < fixed) return 0;
  uint8_t* logBlock = out + wp_backup::backupSize(engine.vocabCount, 0);
  wp_backup::LogArchive archive;
  if (DayLogRing::readArchive(logBlock, capacity - fixed, archive.count)) archive.bytes = logBlock;
  return wp_backup::serializeBackup(engine, gp3.save, dayLog, vocab.packCrc, out, capacity,
                                    &gp3.v35, &g35, &r37, archive);
}

bool hookRestoreBackup(void*, const uint8_t* data, size_t size) {
  if (storageReadOnly) return false;
  bool hasExtension = false;
  if (!wp_backup::deserializeBackup(data, size, vocab.wordCount, vocab.packCrc,
                                    engine, gp3.save, dayLog, &gp3.v35, &g35, &hasExtension, &r37, DayLogRing::replaceArchive)) {
    uint32_t packCrc;
    uint16_t wordCount;
    if (wp_backup::inspectHeader(data, size, packCrc, wordCount) &&
        (packCrc != vocab.packCrc || wordCount != vocab.wordCount)) {
      setSpeech("请先切换对应词书", 3500);
    }
    return false;
  }
  const uint32_t now = millis();
  engine.cfg.activePack = vocab.activePackId;
  sfx.enabled = (engine.cfg.sound != 0);
  epochSyncedThisBoot = false;
  lightTouch.reset();
  lightNight.reset();
  loadShelfEvolution(true, hasExtension);
  prepareGrowthDay();
  if (!hasExtension) gp3.v35.dailyMiniFish = 0;
  gp3Dirty = v35Dirty = g35Dirty = true;
  r37Dirty |= data[3] == '3';
  dailySummaryDay = 0;
  postBoxContinue = POST_BOX_NONE;
  boxPlaying = false;
  storage.markDirty();
  curScreen = SCR_HOME;
  flushAllSaves(now, true);
  if (hasDirtySaves()) return false;
  sfx.playChest();
  setSpeech("存档已还原喵!", 3500);
  return true;
}

void initCompanionHooks() {
  CompanionHooks h{};
  h.getSnapshot   = hookGetSnapshot;
  h.getProfile    = hookGetProfile;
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
uint8_t currentEggProgress() {
  uint16_t learned = 0;
  for (const auto& slot : shelf) learned += slot.learned;
  return wp_growth::eggProgress(g35, learned);
}

void beginRoundGrowth(bool daily, bool consumeSnackBuff) {
  roundStartGp = g35.gp;
  roundStartEgg = currentEggProgress();
  summaryStage = engine.pet.stage;
  summaryStartMs = 0;
  roundNewShiny = roundNewLegendary = 0;
  roundCharm = {};
  roundFastCrits = 0;
  roundAnswerMs = 0;
  roundStartTreasures = r37.treasureOwned;
  roundStartIslands = IslandProgress::litCount(shelf[vocab.activePackId].box2);
  nemesisWordIdx = NemesisFinder::find(engine.words, engine.vocabCount);
  roundBuff = {};
  treasureTargets = {};
  if (daily) {
    if (consumeSnackBuff &&
        (g35.snackCombo || (r37.flags & (wp_rewards::MILK_SHIELD_PENDING | wp_rewards::CAKE_BUFF_PENDING)))) {
      roundBuff = wp_rewards::consumeSnack(r37, g35, engine);
      g35Dirty = r37Dirty = true;
      storage.markDirty();
    }
    treasureTargets = wp_rewards::pickTargets(r37, engine, roundBuff.cake);
  }
  qv.shownCombo = engine.combo();
}

inline bool charmsEnabled() {
  return !(c40.flags & wp_commercial::FOCUS_MODE) && engine.stat.answered > 0;
}

bool beginDailyExpedition(uint32_t now, bool consumeSnackBuff) {
  prepareRewardDay();
  if (engine.pet.flags & PET_FLAG_IN_BOX) {
    if (rescue.start(engine)) {
      curScreen = SCR_RESCUE;
      buildCrossQuestionForWord(rescue.words[rescue.step], Q_EN_TO_CN, wpRng, now);
      return true;
    }
  }
  uint16_t n = engine.startDailyExpedition(vocab.wordCount, wpRng);
  if (n == 0) { setSpeech("今天词都学完啦!", 2500); return false; }
  summaryWasDaily = true;
  summaryWrongOnly = false;
  beginRoundGrowth(true, consumeSnackBuff);
  if (r37Dirty) flushDirtySaves(now);
  qv.feverUntil = 0;
  if (charmsEnabled()) {
    drawCharmChoices(wpRng(), charmChoices);
    curScreen = SCR_CHARM;
  } else {
    prepareCurrentQuestion(now);
  }
  return true;
}

bool beginFreePractice(bool wrongOnly, uint32_t now) {
  const uint16_t n = wrongOnly ? engine.startWeakFiveChallenge(vocab.wordCount, wpRng)
                               : engine.startFreePractice(vocab.wordCount, false, wpRng);
  if (n == 0) {
    setSpeech(wrongOnly ? "暂无顽固错词!" : "暂无词库!", 2500);
    curScreen = SCR_HOME;
    return false;
  }
  summaryWasDaily = false;
  summaryWrongOnly = wrongOnly;
  beginRoundGrowth(false, false);
  qv.feverUntil = 0;
  prepareCurrentQuestion(now);
  return true;
}

SummaryActionState computeSummaryActions() {
  SummaryActionState state;
  state.wasDaily = summaryWasDaily;
  state.wrongOnly = summaryWrongOnly;
  if (state.wasDaily) {
    const uint16_t learned = engine.countWordsInBoxAtLeast(1);
    const uint16_t limit = engine.dailyNewLimit();
    uint16_t unseen = 0;
    for (uint16_t i = 0; i < engine.vocabCount && unseen < limit; ++i) {
      if (engine.words[i].box == 0 && !engine.firstAnsweredToday(i)) ++unseen;
    }
    state.remainingDaily = engine.countUnansweredDueWords() + unseen;
    state.canReinforce = learned > 0;
  } else {
    state.canContinueFree = state.wrongOnly ? engine.weakFive.total > 0 : vocab.wordCount > 0;
  }
  return state;
}

const SummaryActionState& currentSummaryActions() {
  if (cachedSummaryDay != engine.day.studyDay) {
    cachedSummaryActions = computeSummaryActions();
    cachedSummaryDay = engine.day.studyDay;
  }
  return cachedSummaryActions;
}

void startSummaryContinuation(uint8_t next, uint32_t now) {
  const bool started = next == POST_BOX_DAILY
      ? beginDailyExpedition(now, summaryConsumesSnackBuff(currentSummaryActions().continueKind()))
      : beginFreePractice(summaryWrongOnly, now);
  if (!started) returnHomeFromExpedition(now);
}

void beginBossBattle(uint32_t now) {
  prepareRewardDay();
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
  if (vocab.releaseRamCacheForRadio() && wifiPortal.begin(&companion)) {
    curScreen = SCR_WIFI;
    sfx.playSelect();
  } else {
    sfx.playWrong();
    vocab.reloadRamCacheAfterRadio();
    setSpeech("热点启动失败!", 2500);
  }
}

void beginMultiplayer(uint32_t now) {
  if (vocab.releaseRamCacheForRadio() && multi.begin(engine.pet.stage, engine.pet.branch, gp3.save.decoEquipped, vocab.packCrc)) {
    ms = {};
    strncpy(ms.notice, "搜索附近掌机中...", sizeof(ms.notice) - 1);
    curScreen = SCR_MULTI;
    multi.sendBeacon(now);
  } else {
    sfx.playWrong();
    vocab.reloadRamCacheAfterRadio();
    setSpeech("联机启动失败!", 2500);
  }
}

void buildDuelQuestion(uint32_t now) {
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
  for (auto& score : ms.roundScores) score = {};
  ms.invitePending = false;
  ms.builtInDuel = packCrc != vocab.packCrc;
  ms.fishEarned = 0;
  ms.duelScored = false;
  duelPrngState = seed ? seed : 1;
  buildDuelQuestion(now);
  sfx.playBoot();
}

void nextDuelRound(uint32_t now) {
  const auto& score = ms.roundScores[ms.round];
  if (score.localAnswer != wp_duel::NO_SCORE || score.peerAnswer != wp_duel::NO_SCORE) {
    if (score.localAnswer < score.peerAnswer ||
        (score.localAnswer == score.peerAnswer && multi.localWinsTie())) ++ms.myScore;
    else ++ms.peerScore;
  }
  ms.round++;
  if (ms.round >= wp_duel::ROUND_COUNT) {
    ms.mode = MULTI_DUEL_RESULT;
    ms.duelScored = true;
    if (ms.myScore > ms.peerScore) {
      ms.fishEarned = grantMiniFish(3);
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

uint8_t growthPercent(uint32_t gp, uint8_t stage, uint8_t egg) {
  if (!stage) return egg;
  const uint32_t target = stage == 1 ? 800 : 4000;
  return min(gp, target) * 100 / target;
}

struct TreasureArt {
  const char* name;
  const char* description;
  uint64_t pixels;
};

static constexpr TreasureArt TREASURES[] = {
  {"河边小石", "晒过太阳的石头", 0x003C7EFFFF7E3C00ULL},
  {"弯月鱼干", "香气会拐弯", 0x0C18306068783800ULL},
  {"松果帽子", "松鼠也想戴", 0x183C5A7E3C241800ULL},
  {"纸折小船", "载着午后的风", 0x0008081C2A7E3C00ULL},
  {"蓝玻璃珠", "装下了一片天", 0x003C62C3C3FF7E00ULL},
  {"粉色纽扣", "给云朵系上", 0x003C7E5A5A7E3C00ULL},
  {"风中羽毛", "轻得能打盹", 0x060E1C3C58703060ULL},
  {"袋里栗子", "闻着像秋天", 0x003C7EFFFF422400ULL},
  {"小花书签", "记住这一页", 0x183C183C18081C1CULL},
  {"细格手帕", "叠成小方块", 0x007E5A667E667E00ULL},
  {"云朵杯子", "热气长出耳朵", 0x243C007C46467C38ULL},
  {"星星发卡", "夹住一束星光", 0x18187E3C3C660003ULL},
  {"雨滴铃铛", "摇一摇就下雨", 0x183C3C3C7E001800ULL},
  {"枫叶邮票", "寄往秋天的信", 0x7E5A7E5A7E5A7E00ULL},
  {"月亮怀表", "把夜晚留慢些", 0x183C007E66D27E3CULL},
  {"会唱的贝壳", "海风躲在里面", 0x183C5AA5FF7E3C18ULL},
};

static constexpr const char* BADGE_NAMES[] = {
  "破壳而出", "少年小喵", "大魔法师", "连击新星",
  "连击大师", "百怪驯服", "千怪传说", "千题勇者",
  "完美一周", "陪伴满月", "百日同行", "闪光猎人",
  "传说收藏", "魔王克星", "快判之星", "宝物大亨"
};

static constexpr const char* SKIN_NAMES[] = {"奶油", "小橘", "蓝灰", "三花", "暹罗", "煤球", "樱花"};
static constexpr const char* SKIN_REQUIREMENTS[] = {
  "", "陪伴7天", "徽章4枚", "宝物8件", "徽章8枚", "D30 120鱼", "宝物集齐"
};

void drawTreasureIcon(uint8_t item, int x, int y, int scale, uint16_t color) {
  uint64_t pixels = TREASURES[item].pixels;
  for (int row = 7; row >= 0; --row) {
    const uint8_t bits = pixels;
    for (int col = 0; col < 8; ++col) {
      if (bits & (0x80 >> col)) disp.fillRect(x + col * scale, y + row * scale, scale, scale, color);
    }
    pixels >>= 8;
  }
}

void drawChestMark(int x, int y, int scale) {
  disp.fillRoundRect(x, y, 10 * scale, 8 * scale, Col::GOLD);
  disp.fillRect(x, y + 3 * scale, 10 * scale, scale, Col::ORANGE);
  disp.fillRect(x + 4 * scale, y + 3 * scale, 2 * scale, 2 * scale, Col::CREAM);
}

void drawRewardCodex() {
  const bool treasure = codexTab == 1;
  const uint16_t owned = treasure ? r37.treasureOwned : r37.badgeBits;
  const uint8_t item = codexCursor % 16;
  const bool unlocked = owned & (1u << item);
  char count[34];
  snprintf(count, sizeof(count), "%s %d/16  %u/16", treasure ? "宝物" : "徽章",
           __builtin_popcount(owned), item + 1);
  disp.drawTextCentered(21, count, Col::CYAN);
  disp.fillRoundRect(6, 37, 148, 71, Col::PANEL_CARD);
  disp.drawTextCentered(47, treasure ? (unlocked ? TREASURES[item].name : "未知宝物")
                                     : BADGE_NAMES[item], unlocked ? Col::GOLD : Col::WARM_GRAY);
  if (treasure && unlocked) {
    drawTreasureIcon(item, 72, 64, 2, item < 10 ? Col::GOLD : item < 14 ? Col::CYAN : Col::PURPLE);
    disp.drawTextCentered(89, TREASURES[item].description, Col::CREAM);
  } else {
    disp.drawTextCentered(74, unlocked ? "已获得" : "未获得", Col::WARM_GRAY);
  }
  if (treasure) {
    snprintf(count, sizeof(count), "碎片%u/6 星尘%u/5", r37.shards, r37.dust);
    disp.drawTextCentered(112, count, Col::WARM_GRAY);
  } else {
    disp.drawTextCentered(112, "A切图鉴 上下浏览", Col::WARM_GRAY);
  }
}

void startBox(uint32_t now) {
  if (boxPlaying || !r37.boxesPending) return;
  boxPlaying = true;
  boxStartMs = now;
  boxResult = {};
}

void advanceBox(uint32_t now) {
  if (!boxPlaying) return;
  const uint32_t age = now - boxStartMs;
  if (boxResult.kind == wp_rewards::BoxResult::NONE && age >= 500) {
    boxResult = wp_rewards::openBox(r37, engine, g35, wpRng);
    r37Dirty = true;
    g35Dirty |= boxResult.kind == wp_rewards::BoxResult::FISH && boxResult.amount;
    storage.markDirty();
    updateRewardUnlocks();
    flushAllSaves(now, true);
    sfx.playChest();
  }
  if (age < 1200) return;
  boxPlaying = false;
  if (postBoxContinue == POST_BOX_NONE) return;
  if (curScreen == SCR_SUMMARY &&
      (boxResult.kind == wp_rewards::BoxResult::NEW_TREASURE || boxResult.kind == wp_rewards::BoxResult::PITY) &&
      summaryHighFiveActive()) {
    // Let the player celebrate the newly opened treasure before continuing.
    postBoxContinue = POST_BOX_NONE;
    lightTouch.reset();
    return;
  }
  const uint8_t next = takePostBoxContinue(postBoxContinue, r37.boxesPending);
  if (next == POST_BOX_NONE) startBox(now);
  else startSummaryContinuation(next, now);
}

void drawBox(uint32_t now) {
  const uint32_t age = now - boxStartMs;
  const bool flash = age >= 400 && age < 500;
  disp.fillRoundRect(8, 24, 144, 77, flash ? Col::CREAM : Col::PANEL_CARD);
  disp.roundRect(8, 24, 144, 77, Col::GOLD);
  if (boxResult.kind == wp_rewards::BoxResult::NONE) {
    drawChestMark(65 + (int(age / 45) % 3 - 1) * 3, 41, 3);
    disp.drawTextCentered(77, "幸运盲盒", flash ? Col::DARK_TEXT : Col::GOLD);
    return;
  }
  const char* label;
  char line[27];
  switch (boxResult.kind) {
    case wp_rewards::BoxResult::DUST: snprintf(line, sizeof(line), "[星尘+%u]", boxResult.amount); label = line; break;
    case wp_rewards::BoxResult::PITY: label = "[星尘满!保底新宝物]"; break;
    case wp_rewards::BoxResult::FISH: snprintf(line, sizeof(line), "宝物集齐 +%u鱼", boxResult.amount); label = line; break;
    default: label = "[新宝物!]"; break;
  }
  if (boxResult.kind == wp_rewards::BoxResult::FISH) {
    drawPixelArt(disp, 70, 47, ICON_FISH, 10, 7, 2, 1);
  } else {
    drawTreasureIcon(boxResult.treasure, 72, 31, 2, Col::GOLD);
    disp.drawTextCentered(55, TREASURES[boxResult.treasure].name, Col::CREAM);
  }
  disp.drawTextCentered(78, label, Col::GOLD);
}

int shopItemCount() {
  return shopTab == 2 ? wp_growth::ACCESSORY_COUNT + 7 : shopTab == 0 ? 6 : 5;
}

void drawOwnPet(int x, int baseY, uint8_t stage, PetMoodAnim anim, uint32_t now) {
  drawPetWithBranch(disp, x, baseY, stage, engine.pet.branch, anim, now, 2,
                    stage ? 0 : currentEggProgress(), g35.equipped, r37.skinEquipped);
}

const char* slotStar(uint8_t slot) {
  const uint8_t bits = shelfStars(slot, vocab.wordCount);
  return bits & 4 ? "金" : bits & 2 ? "银" : bits & 1 ? "铜" : "-";
}

int silverProgress() {
  return engine.vocabCount ? shelf[vocab.activePackId].box5 * 100 / engine.vocabCount : 0;
}

void drawNextGoal() {
  char goal[48];
  int progress = 0;
  const uint8_t stage = engine.pet.stage;
  const int tasks = __builtin_popcount(g35.questBits);
  if (!stage) {
    uint32_t learned = 0;
    for (const auto& s : shelf) learned += s.learned;
    progress = wp_growth::eggProgress(g35, static_cast<uint16_t>(min<uint32_t>(UINT16_MAX, learned)));
    const unsigned eggStep = min<unsigned>(4u, static_cast<unsigned>(max<uint32_t>(g35.gp, learned)));
    if (!progress) snprintf(goal, sizeof(goal), "蛋0%% 学1词");
    else if (progress == 30) snprintf(goal, sizeof(goal), "蛋30%% 差%u词裂纹", 5u - eggStep);
    else if (progress == 60) snprintf(goal, sizeof(goal), "蛋60%% 完成远征");
    else if (g35.gp < 3) snprintf(goal, sizeof(goal), "破蛋差%luGP", (unsigned long)(3 - g35.gp));
    else snprintf(goal, sizeof(goal), g35.lastCompanionDay == engine.day.studyDay ? "明天远征破蛋!" : "完成远征破蛋!");
  } else if (tasks < 3) {
    snprintf(goal, sizeof(goal), "任务%d/3 上键看", tasks);
    progress = tasks * 100 / 3;
  } else {
    const wp_growth::Accessory* next = nullptr;
    for (const auto& item : wp_growth::ACCESSORIES) {
      if (!item.price && item.day > g35.companionDays && item.day - g35.companionDays <= 3) {
        next = &item;
        break;
      }
    }
    const uint16_t titleDay = g35.companionDays < 7 ? 7 : g35.companionDays < 30 ? 30 : 90;
    if (titleDay > g35.companionDays && titleDay - g35.companionDays <= 3 &&
        (!next || titleDay < next->day)) {
      snprintf(goal, sizeof(goal), "再%u天->%s", titleDay - g35.companionDays, wp_growth::companionTitle(titleDay));
      progress = g35.companionDays * 100 / titleDay;
    } else if (next) {
      snprintf(goal, sizeof(goal), "再%u天->%s", next->day - g35.companionDays, next->name);
      progress = g35.companionDays * 100 / next->day;
    } else if (stage < 3) {
      snprintf(goal, sizeof(goal), "GP %lu/%u->%s", (unsigned long)g35.gp, stage == 1 ? 800 : 4000,
               stage == 1 ? "少年" : "成年");
      progress = growthPercent(g35.gp, stage, 0);
    } else {
      const auto& slot = shelf[vocab.activePackId];
      const uint8_t stars = shelfStars(vocab.activePackId, engine.vocabCount);
      const int percent = !engine.vocabCount ? 0 : stars & 2 ? slot.rare * 100 / engine.vocabCount : silverProgress();
      snprintf(goal, sizeof(goal), "闪光%u %s星%d%%", slot.rare, stars & 2 ? "金" : "银", percent);
      progress = min(100, percent * 100 / (stars & 2 ? 90 : 60));
    }
  }
  disp.drawText(3, 97, goal, Col::CREAM);
  const int x = disp.measureUtf8(goal) + 7;
  if (x < 155) drawProgressBar(x, 99, 157 - x, 7, progress, Col::GREEN, Col::PANEL_CARD);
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
  using namespace CommercialCol;
  disp.fillRect(0, 0, SCREEN_W, 16, BAR);
  disp.hline(0, 15, SCREEN_W, Col::BORDER);
  drawPixelArt(disp, 4, 4, ICON_FISH, 10, 7, 1, engine.pet.stage);
  char coinBuf[10];
  snprintf(coinBuf, sizeof(coinBuf), "%u", engine.pet.fish);
  disp.drawAsciiStr(16, 5, coinBuf, Col::YELLOW, 1);

  char rightBuf[20];
  const uint16_t due = engine.countUnansweredDueWords();
  const uint8_t limit = engine.dailyNewLimit();
  unsigned newLeft = 0;
  for (uint16_t i = 0; i < engine.vocabCount && newLeft < limit; ++i) {
    if (engine.words[i].box == 0 && !engine.firstAnsweredToday(i)) ++newLeft;
  }
  const bool todayDone = !due && !newLeft;
  if (!todayDone) {
    snprintf(rightBuf, sizeof(rightBuf), "复%u新%u", due, newLeft);
  } else {
    strcpy(rightBuf, "今日OK");
  }
  const int rightX = 157 - disp.measureUtf8(rightBuf);
  disp.drawText(rightX, 2, rightBuf, todayDone ? PASS : ACCENT);

  int tagX = 16 + static_cast<int>(strlen(coinBuf)) * 6 + 6;
  char dayBuf[10];
  snprintf(dayBuf, sizeof(dayBuf), "D%u", engine.day.studyDay);
  const int dayW = static_cast<int>(strlen(dayBuf)) * 6;
  if (tagX + dayW + 4 <= rightX) {
    disp.drawAsciiStr(tagX, 5, dayBuf, Col::CYAN, 1);
    tagX += dayW + 5;
  }
  if (!sfx.enabled && tagX + 14 <= rightX) {
    disp.drawText(tagX, 2, "静", MUTED);
    tagX += 14;
  }
  if (focusMode() && tagX + 26 <= rightX) {
    disp.drawText(tagX, 2, "专注", Col::CYAN);
  }

  drawPetRoom(16, 82, now);

  const char* homeMessage = storageReadOnly ? "只读保护 上键查看"
                          : (beforeDeadline(now, speechUntil) && speechText[0]) ? speechText
                          : nullptr;
  if (homeMessage) {
    int tw = disp.measureUtf8(homeMessage);
    int bw = min(152, tw + 10);
    int bx = (SCREEN_W - bw) / 2;
    disp.fillRoundRect(bx, 18, bw, 16, storageReadOnly ? Col::DARK_RED : Col::PANEL_BG);
    disp.roundRect(bx, 18, bw, 16, storageReadOnly ? Col::RED : Col::GOLD);
    disp.drawText(bx + (bw - tw) / 2, 20, homeMessage, storageReadOnly ? Col::WHITE : Col::CREAM);
  }

  if (engine.pet.flags & PET_FLAG_IN_BOX) {
    drawCardboardBoxPet(disp, 80, 78, now);
  } else {
    PetMoodAnim anim = petAnim;
    int petX = 80;
    if (!beforeDeadline(now, petAnimUntil)) {
      if (lightTouchHomeActive() && lightTouch.isCovering(now)) {
        anim = ANIM_HAPPY;
        if (!engine.pet.stage) petX += (now / 120) % 2 ? 1 : -1;
      } else if (isNightMode) anim = ANIM_SLEEP;
      else if (engine.pet.hunger < 25 || engine.pet.mood < 25) anim = ANIM_SAD;
      else anim = ANIM_IDLE;
    }
    drawOwnPet(petX, 77, engine.pet.stage, anim, now);
  }

  if (friendActive && beforeDeadline(now, friendUntilMs)) {
    drawFriendKitty(disp, 80, 76, friendStage, friendBranch, now);
  } else {
    friendActive = false;
  }
  if (!focusMode() && gp3.isBossReady(engine)) {
    disp.fillRoundRect(5, 38, 34, 14, Col::DARK_RED);
    disp.roundRect(5, 38, 34, 14, Col::RED);
    disp.drawAsciiStr(10, 42, "BOSS", Col::YELLOW, 1);
  }
  if (g35.plaqueLevel) {
    char plaque[16];
    snprintf(plaque, sizeof(plaque), "牌%lu", (unsigned long)g35.plaqueLevel);
    const int width = disp.measureUtf8(plaque);
    disp.fillRoundRect(147 - width, 65, width + 8, 14, Col::PANEL_BG);
    disp.drawText(151 - width, 66, plaque, Col::GOLD);
  }
  drawParticles();

  disp.fillRect(0, 82, SCREEN_W, 27, Col::PANEL_BG);
  disp.hline(0, 82, SCREEN_W, Col::BORDER);

  disp.drawText(3, 84, "饱食", Col::ORANGE);
  drawProgressBar(29, 86, 48, 8, engine.pet.hunger, engine.pet.hunger < 25 ? Col::RED : Col::ORANGE, Col::PANEL_CARD);

  disp.drawText(82, 84, "心情", Col::PINK);
  drawProgressBar(108, 86, 49, 8, engine.pet.mood, engine.pet.mood < 25 ? Col::RED : Col::PINK, Col::PANEL_CARD);

  drawNextGoal();

  disp.fillRect(0, 109, SCREEN_W, 19, BAR);
  disp.hline(0, 109, SCREEN_W, Col::BORDER);
  const char* TABS[4] = {"学习", "练习", "小屋", "档案"};
  for (int i = 0; i < 4; ++i) {
    int tx = i * 40;
    if (i == homeTab) {
      disp.fillRoundRect(tx + 2, 111, 36, 16, SEL);
      disp.roundRect(tx + 2, 111, 36, 16, ACCENT);
    }
    disp.drawText(tx + 8, 113, TABS[i], i == homeTab ? Col::YELLOW : MUTED);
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

  drawWordMonster(disp, 122, 24, qv.word.en, qv.word.posId, item->hp, item->maxHp, false, false, now, 2,
                  wp_growth::monsterRarity(engine.words[item->wordIdx].box));
  drawMonsterHpBar(disp, 124, 46, item->hp, item->maxHp);
  disp.drawAsciiStr(12, 24, qv.word.pos, Col::CYAN, 1);
  disp.drawAsciiFitCentered(10, 30, 108, 16, qv.word.en, Col::WHITE, 2);
  disp.drawIpaCentered(10, 49, 108, qv.word.ipa, Col::CYAN);
  disp.hline(14, 60, 132, Col::BORDER);
  disp.drawTextCentered(67, qv.word.cnFull, Col::YELLOW);
  disp.drawTextCentered(86, "记住了就迎战词怪!", Col::GREEN);

  bool pulse = ((now / 400) % 2) == 0;
  disp.drawTextCentered(111, "按A迎战  B返回", pulse ? Col::YELLOW : Col::CREAM);
}

void drawQuizPetFx(uint32_t now) {
  if (!engine.pet.stage) {
    disp.fillRect(11, 113, 24, 13, Col::PANEL_CARD);
    WordPetArt::drawGrowingEgg(disp, 23, 124, currentEggProgress(), now, 1);
  }
  juice.drawQuizFx(disp, now);
}

void renderCharm() {
  disp.clear(Col::PANEL_BG);
  disp.drawTextCentered(8, "选择祝福护符", Col::GOLD);
  static constexpr const char* keys[] = {"左", "下/A", "右"};
  for (int i = 0; i < 3; ++i) {
    const int x = 2 + 53 * i;
    const int center = x + 25;
    const auto& card = CHARM_TEXT[charmChoices[i]];
    const uint16_t accent = i == 1 ? Col::GOLD : Col::CYAN;
    disp.fillRoundRect(x, 30, 50, 66, Col::PANEL_CARD);
    disp.roundRect(x, 30, 50, 66, accent);
    disp.drawText(center - disp.measureUtf8(card.name) / 2, 36, card.name, accent);
    disp.drawText(center - disp.measureUtf8(card.description) / 2, 53, card.description, Col::CREAM);
    disp.drawText(center - disp.measureUtf8(card.detail) / 2, 66, card.detail, Col::CREAM);
    disp.drawText(center - disp.measureUtf8(keys[i]) / 2, 81, keys[i], accent);
  }
  disp.drawTextCentered(109, "B跳过护符", Col::WARM_GRAY);
}

void renderQuiz(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const bool isNemesis = qv.wordIdx == nemesisWordIdx;
  bool feverActive = beforeDeadline(now, qv.feverUntil);
  uint16_t feverDur = getBranchPerks(engine.pet.branch).feverDurationMs + (roundBuff.cake ? 5000 : 0);
  int feverPct = feverActive ? static_cast<int>((qv.feverUntil - now) * 100 / feverDur)
                             : min<int>(100, qv.shownCombo * 20);

  disp.fillRect(0, 0, SCREEN_W, 11, Col::PANEL_CARD);
  char hudLeft[16];
  snprintf(hudLeft, sizeof(hudLeft), "%u/%u", engine.itemIndex + 1, max<uint16_t>(1, engine.itemCount));
  disp.drawAsciiStr(3, 2, hudLeft, Col::CREAM, 1);
  drawMonsterHpBar(disp, 42, 4, qv.shownHp, qv.shownMaxHp, isNemesis);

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

  if (!qv.monsterTamed) {
    drawWordMonster(disp, 134, 14, qv.word.en, qv.word.posId, qv.shownHp, qv.shownMaxHp,
                    qv.monsterHurt, false, now, 2, wp_growth::monsterRarity(engine.words[qv.wordIdx].box),
                    isNemesis);
  }
  if (qv.treasureBit) drawChestMark(149, 31, 1);

  if (qv.word.ipa[0] && (qv.qType == Q_EN_TO_CN || qv.answered)) {
    disp.drawAsciiFitCentered(2, 12, 128, 16, qv.word.en, Col::WHITE, 2);
    disp.drawIpaCentered(2, 30, 128, qv.word.ipa, Col::CYAN);
  } else if (qv.qType == Q_EN_TO_CN) {
    disp.drawAsciiFitCentered(2, 13, 128, 25, qv.promptText, Col::WHITE, 2);
  } else if (qv.qType == Q_CN_TO_EN) {
    disp.drawTextWrapped2Lines(2, 12, 128, 27, qv.promptText, Col::YELLOW);
  } else {
    disp.drawAsciiFitCentered(2, 12, 128, 16, qv.promptText, Col::WHITE, 2);
    disp.drawText(6, 27, qv.word.cnShort, Col::CYAN);
  }

  if (qv.recallHidden) {
    disp.fillRoundRect(8, 48, 144, 52, Col::PANEL_CARD);
    disp.roundRect(8, 48, 144, 52, Col::BORDER);
    disp.drawTextCentered(57, "先在心里回想", Col::CREAM);
    disp.drawTextCentered(78, "按A亮选项  B退出", Col::WARM_GRAY);
    juice.drawQuizBottomBar(disp, encodePetStage(engine.pet.stage, r37.skinEquipped), now,
                            feverActive, feverPct, isNemesis ? "宿敌来袭!" : nullptr, NEMESIS_COLOR);
    drawQuizPetFx(now);
    return;
  }

  drawCrossAnswerCards(now);
  const char* status = qv.answered ? qv.statusMsg : qv.fallbackList ? LIST_QUIZ_HINT : CROSS_QUIZ_HINT;
  if (!qv.answered && isNemesis && now - qv.questionShownAt < 1100) status = "宿敌来袭!";
  juice.drawQuizBottomBar(disp, encodePetStage(engine.pet.stage, r37.skinEquipped), now, feverActive, feverPct,
                          qv.exitRequested ? "再按B退出远征" : status,
                          qv.exitRequested ? Col::YELLOW : (!qv.answered && isNemesis ? NEMESIS_COLOR : qv.statusCol));
  drawQuizPetFx(now);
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
  juice.drawQuizBottomBar(disp, encodePetStage(engine.pet.stage, r37.skinEquipped), now, false, (rescue.step * 100) / max<uint8_t>(1, rescue.count),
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
  juice.drawQuizBottomBar(disp, encodePetStage(engine.pet.stage, r37.skinEquipped), now, charging, charging ? chargePct : (boss.bossHp * 20),
                          msg, charging ? Col::YELLOW : (dodged ? Col::CYAN : Col::CREAM));
  juice.drawQuizFx(disp, now);
}

void renderTrueFalse(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  if (sprint.finished) {
    disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
    disp.drawTextCentered(2, "快判冲刺结算!", Col::YELLOW);
    drawPetWithBranch(disp, 34, 68, engine.pet.stage, engine.pet.branch, ANIM_HAPPY, now, 2, 0, nullptr, r37.skinEquipped);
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
  const ExpeditionSummary& summary = engine.summary;
  const uint32_t age = now - summaryStartMs;
  const uint32_t elapsed = min<uint32_t>(age, 1000);
  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
  char line[38];
  if (engine.weakFive.total) {
    snprintf(line, sizeof(line), "独立想起 %u/5", engine.weakFive.independentHits);
    disp.drawTextCentered(2, line, Col::YELLOW);
  } else {
    disp.drawTextCentered(2, "远征结算", Col::YELLOW);
  }
  const uint32_t highFiveAge = now - summaryHighFiveMs;
  const bool celebrating = summaryHighFiveDone && highFiveAge < 1700;
  const int jump = celebrating && highFiveAge < 520
      ? 12 - abs(static_cast<int>(highFiveAge) - 260) * 12 / 260 : 0;
  drawOwnPet(26, 57 - jump, engine.pet.stage, ANIM_HAPPY, now);

  snprintf(line, sizeof(line), "答对%u/%u", summary.correct, summary.answered);
  disp.drawText(50, 18, line, Col::GREEN);
  snprintf(line, sizeof(line), "新%u 升%u", summary.newLearned, summary.promoted);
  disp.drawText(50, 31, line, Col::CYAN);
  snprintf(line, sizeof(line), "+%luGP +%u鱼", (unsigned long)(g35.gp - roundStartGp), summary.fishEarned);
  disp.drawText(50, 44, line, Col::GOLD);
  const uint32_t accuracy = summary.answered ? uint32_t{summary.correct} * 100 / summary.answered : 0;
  snprintf(line, sizeof(line), "%lu%%", (unsigned long)accuracy);
  disp.drawAsciiFitCentered(124, 46, 32, 9, line, Col::CREAM, 1);
  if (summaryStamped) {
    const uint32_t stampAge = age - FlowTiming::STAMP_MS;
    const int shake = stampAge < 140 ? (stampAge / 30 % 2 ? 1 : -1) : 0;
    const uint16_t color = roundGrade == GRADE_S ? Col::GOLD : roundGrade == GRADE_A ? Col::GREEN : rgb565(96, 167, 242);
    const char grade[] = {"BAS"[roundGrade], '\0'};
    disp.fillRoundRect(126 + shake, 18, 29, 25, Col::PANEL_CARD);
    disp.roundRect(126 + shake, 18, 29, 25, color);
    disp.drawAsciiStr(135 + shake, 23, grade, color, 2);
    if (roundGrade == GRADE_S) {
      const int x = 130 + shake + (stampAge / 225 % 2) * 20;
      disp.hline(x - 1, 22, 3, Col::CREAM);
      disp.vline(x, 21, 3, Col::CREAM);
    }
  }
  const int from = growthPercent(roundStartGp, summaryStage, roundStartEgg);
  const int to = engine.pet.stage > summaryStage ? 100 : growthPercent(g35.gp, summaryStage, currentEggProgress());
  snprintf(line, sizeof(line), summaryStage == 0 ? "破蛋 %d%%" : summaryStage == 1 ? "少年 %d%%" : "成年 %d%%", to);
  disp.drawText(8, 59, line, Col::CREAM);
  drawProgressBar(70, 61, 82, 8, from + (to - from) * static_cast<int>(elapsed) / 1000, Col::GREEN, Col::PANEL_CARD);
  const bool trialWon = summaryStamped && roundCharm.charm == CHARM_TRIAL && roundGrade == GRADE_S;
  if (trialWon && (!(roundNewShiny || roundNewLegendary) || age / 2200 % 2 == 0)) {
    disp.drawTextCentered(72, "大师全对!", Col::GOLD);
  } else if (roundNewShiny || roundNewLegendary) {
    if (roundNewShiny && roundNewLegendary) snprintf(line, sizeof(line), "新闪光+%u 传说+%u!", roundNewShiny, roundNewLegendary);
    else snprintf(line, sizeof(line), roundNewLegendary ? "新传说词怪+%u!" : "新闪光词怪+%u!",
                  roundNewLegendary ? roundNewLegendary : roundNewShiny);
    disp.drawTextCentered(72, line, Col::GOLD);
  }
  if (roundEndIslands > roundStartIslands && (age < 2200 || age / 2200 % 2 == 0)) {
    snprintf(line, sizeof(line), "点亮新岛: %s!", IslandProgress::name(roundEndIslands));
    disp.drawTextCentered(85, line, Col::GOLD);
  } else {
    const auto island = IslandProgress::calculate(shelf[vocab.activePackId].box2, engine.vocabCount);
    snprintf(line, sizeof(line), "%02u%s %u/50", island.islandNo, island.name, island.progressInIsland);
    disp.drawTextCentered(85, line, Col::CYAN);
  }
  if (celebrating) {
    juice.drawStarRain(disp, now);
    disp.fillRect(0, 98, SCREEN_W, 12, Col::PANEL_BG);
    disp.drawTextCentered(98, "击掌成功!太棒啦!", Col::GOLD);
  } else if (summaryHighFiveActive()) {
    disp.drawTextCentered(98, "划Light窗击掌!", Col::WARM_GRAY);
  }
  const SummaryActionState actions = currentSummaryActions();
  if (actions.continueKind() == CONT_NONE) {
    disp.drawTextCentered(113, "按A/B回主页", Col::YELLOW);
  } else {
    formatContinueLabel(actions, line, sizeof(line));
    const char* back = "B回主页";
    disp.fillRoundRect(4, 110, 88, 16, Col::PANEL_SEL);
    disp.roundRect(4, 110, 88, 16, Col::YELLOW);
    disp.drawText(4 + (88 - disp.measureUtf8(line)) / 2, 112, line, Col::YELLOW);
    disp.fillRoundRect(96, 110, 60, 16, Col::PANEL_CARD);
    disp.roundRect(96, 110, 60, 16, Col::BORDER);
    disp.drawText(96 + (60 - disp.measureUtf8(back)) / 2, 112, back, Col::CREAM);
  }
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
  disp.drawAsciiFitCentered(12, 30, 136, 16, w.en, Col::WHITE, 2);
  disp.drawIpaCentered(12, 49, 136, w.ipa, Col::CYAN);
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

  if (speechText[0] && beforeDeadline(now, speechUntil)) {
    int tw = disp.measureUtf8(speechText);
    const int width = min(152, tw + 8);
    const int x = SCREEN_W - width - 4;
    disp.fillRoundRect(x, 4, width, 15, Col::PANEL_BG);
    disp.roundRect(x, 4, width, 15, Col::GOLD);
    disp.drawText(x + 4, 6, speechText, Col::CREAM);
  }

  PetMoodAnim anim = (beforeDeadline(now, petAnimUntil)) ? petAnim : (isNightMode ? ANIM_SLEEP : ANIM_IDLE);
  if (shopTab == 2 && shopIdx >= wp_growth::ACCESSORY_COUNT) {
    const auto skin = static_cast<uint8_t>(shopIdx - wp_growth::ACCESSORY_COUNT);
    drawPetWithBranch(disp, 80, 59, max<uint8_t>(1, engine.pet.stage), engine.pet.branch,
                      anim, now, 2, 0, g35.equipped, skin);
  } else {
    drawOwnPet(80, 59, engine.pet.stage, anim, now);
  }
  drawParticles();

  disp.fillRect(0, 62, SCREEN_W, 66, Col::PANEL_BG);
  disp.hline(0, 62, SCREEN_W, Col::BORDER);

  static const char* const TABS[] = {"零食", "装扮", "衣橱"};
  for (int tab = 0; tab < 3; ++tab) {
    const int x = 4 + tab * 41;
    if (tab == shopTab) disp.fillRoundRect(x, 63, 37, 14, Col::PANEL_SEL);
    disp.drawText(x + 6, 64, TABS[tab], tab == shopTab ? Col::YELLOW : Col::WARM_GRAY);
  }
  disp.drawAsciiStr(131, 67, "L/R", Col::CYAN, 1);

  const int count = shopItemCount();
  const int startIdx = max(0, min(shopIdx - 1, count - 3));
  for (int row = 0; row < 3; ++row) {
    const int i = startIdx + row;
    const int y = 78 + row * 16;
    const bool selected = i == shopIdx;
    disp.fillRoundRect(4, y, 152, 15, selected ? Col::PANEL_SEL : Col::PANEL_CARD);
    disp.roundRect(4, y, 152, 15, selected ? Col::YELLOW : Col::BORDER);

    const char* name;
    char description[24];
    if (shopTab == 0) {
      static const char* const NAMES[] = {"摸摸头", "小鱼干", "热牛奶", "豪华蛋糕", "连胜护盾", "3日盲盒"};
      static const char* const DESCS[] = {"免费+心情", "2鱼 连击2", "5鱼 连击2盾", "10鱼 连击3"};
      name = NAMES[i];
      if (i == 4) snprintf(description, sizeof(description), "30鱼 %u/2", gp3.v35.streakShields);
      else if (i == 5) {
        const char* status = r37.treasureOwned == wp_rewards::ALL_TREASURES ? "已集齐" :
            wp_rewards::shopBoxAvailable(r37, engine.day.studyDay) ? "40鱼" : "3日限购";
        snprintf(description, sizeof(description), "%s", status);
      } else snprintf(description, sizeof(description), "%s", DESCS[i]);
    } else if (shopTab == 2 && i >= wp_growth::ACCESSORY_COUNT) {
      const int skin = i - wp_growth::ACCESSORY_COUNT;
      name = SKIN_NAMES[skin];
      snprintf(description, sizeof(description), "%s", skin == r37.skinEquipped ? "已穿戴" :
               (r37.skinOwned & (1u << skin)) ? "A穿戴" : SKIN_REQUIREMENTS[skin]);
    } else if (shopTab == 2) {
      const auto& item = wp_growth::ACCESSORIES[i];
      name = item.name;
      if (g35.equipped[item.slot] == i + 1) snprintf(description, sizeof(description), "已穿戴");
      else if (g35.accessoryOwned & (1u << i)) snprintf(description, sizeof(description), "A穿戴");
      else if (g35.companionDays < item.day) snprintf(description, sizeof(description), "陪伴D%u解锁", item.day);
      else snprintf(description, sizeof(description), "%u鱼购买", item.price);
    } else if (i == 4) {
      name = "猫咪铭牌";
      const uint64_t due = wp_growth::plaquePrice(g35.plaqueLevel) - g35.plaquePaid;
      snprintf(description, sizeof(description), "%llu鱼", (unsigned long long)due);
    } else {
      static const char* const NAMES[] = {"木书架", "猫爬架", "暖台灯", "小鱼缸"};
      const uint8_t bit = 1u << i;
      name = NAMES[i];
      if (gp3.save.decoOwned & bit) snprintf(description, sizeof(description), gp3.save.decoEquipped & bit ? "已摆放" : "已拥有");
      else snprintf(description, sizeof(description), "%u鱼购买", GameplayV3::DECO_PRICES[i]);
    }
    disp.drawText(8, y + 1, name, selected ? Col::YELLOW : Col::WHITE);
    disp.drawText(152 - disp.measureUtf8(description), y + 1, description, selected ? Col::CYAN : Col::WARM_GRAY);
  }
  if (shopTab == 0 && (shopIdx == 2 || shopIdx == 3)) {
    disp.fillRect(0, 47, SCREEN_W, 14, Col::PANEL_BG);
    disp.drawTextCentered(48, shopIdx == 2 ? "首错保连击和FEVER" : "FEVER+5秒 再来1宝箱怪", Col::CYAN);
  }
}

void drawCommercialHeader(const char* title) {
  using namespace CommercialCol;
  disp.clear(BG);
  disp.fillRect(0, 0, SCREEN_W, 16, CARD);
  disp.hline(0, 16, SCREEN_W, Col::BORDER);
  disp.drawText(6, 2, title, Col::YELLOW);
}

void drawCommercialChoice(int x, int y, int width, const char* label, bool selected) {
  using namespace CommercialCol;
  disp.fillRoundRect(x, y, width, 17, selected ? SEL : CARD);
  disp.roundRect(x, y, width, 17, selected ? ACCENT : Col::BORDER);
  disp.drawText(x + 5, y + 2, label, selected ? Col::YELLOW : INK);
}

void renderPractice(uint32_t now) {
  using namespace CommercialCol;
  drawCommercialHeader("练习室");
  if (focusMode()) disp.drawText(128, 2, "专注", Col::CYAN);
  static constexpr const char* LABELS[] = {
    "闪卡预习", "错词5词战", "自由练习", "7日魔王战", "真假快答", "音节拼图", "双机对战"
  };
  static_assert(sizeof(LABELS) / sizeof(LABELS[0]) == wp_commercial::PRACTICE_COUNT);
  const int count = wp_commercial::practiceCount(focusMode());
  const int rows = min(4, count);
  const int first = max(0, min(practiceIdx - 1, count - rows));
  for (int i = first; i < first + rows; ++i) {
    drawCommercialChoice(5, 22 + (i - first) * 21, 150, LABELS[i], i == practiceIdx);
  }
  if (beforeDeadline(now, speechUntil) && speechText[0]) {
    disp.drawTextCentered(113, speechText, Col::GOLD);
  } else {
    disp.drawTextCentered(113, "上下选 A进 B返回", MUTED);
  }
}

void renderOnboard(uint32_t now) {
  using namespace CommercialCol;
  static constexpr const char* TITLES[] = {"选择每日新词量", "认领你的词宠蛋", "开始第一词体验!"};
  drawCommercialHeader(TITLES[onboardStep]);
  char step[8];
  snprintf(step, sizeof(step), "%u/3", onboardStep + 1u);
  disp.drawText(134, 2, step, Col::CYAN);
  if (onboardStep == 0) {
    static constexpr const char* LABELS[] = {"5 轻松", "10 标准", "15 进阶", "20 冲刺"};
    for (uint8_t i = 0; i < wp_commercial::PACE_COUNT; ++i) {
      drawCommercialChoice(9 + (i % 2) * 74, 24 + (i / 2) * 21, 68, LABELS[i], i == onboardPace);
    }
    const uint8_t pace = wp_commercial::NEW_PER_DAY[onboardPace];
    const auto plan = wp_commercial::estimateBookPlan(vocab.wordCount, 0, 0, pace, pace);
    char line[32];
    snprintf(line, sizeof(line), "首轮约%u学习日", plan.learningDays);
    disp.drawTextCentered(70, line, ACCENT);
    disp.drawTextWrapped2Lines(4, 86, 152, 24, vocab.packName, MUTED);
  } else {
    drawOwnPet(80, 78, 0, ANIM_HAPPY, now);
    if (onboardStep == 1) {
      char name[32];
      snprintf(name, sizeof(name), "<  %s  >", wp_commercial::PET_NAMES[onboardName]);
      disp.drawTextCentered(84, name, Col::YELLOW);
    } else {
      disp.drawTextCentered(81, "方向键选答案", Col::YELLOW);
      disp.drawTextCentered(96, "A不会  B返回", INK);
    }
  }
  const char* hint = onboardStep == 2 ? "A开始  B跳过" : "A下一步  B跳过";
  disp.drawTextCentered(113, onboardSaveFailed ? "保存失败 请重试" : hint, onboardSaveFailed ? WARN : MUTED);
}

void renderAbout() {
  using namespace CommercialCol;
  drawCommercialHeader("关于与自检");
  disp.drawAsciiStr(6, 23, "WordPet v4.0", INK, 1);
  disp.drawText(128, 20, petName(), ACCENT);
  char line[48];
  if (deviceMacValid) snprintf(line, sizeof(line), "Wi-Fi MAC: %02X%02X", deviceMac[4], deviceMac[5]);
  else strcpy(line, "Wi-Fi MAC: --");
  disp.drawAsciiStr(6, 38, line, INK, 1);
  const esp_reset_reason_t resetReason = esp_reset_reason();
  const char* reason = nullptr;
  switch (resetReason) {
    case ESP_RST_POWERON: reason = "上电"; break;
    case ESP_RST_SW: reason = "重启"; break;
    case ESP_RST_EXT: reason = "外部"; break;
    case ESP_RST_PANIC: reason = "异常"; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: reason = "超时"; break;
    case ESP_RST_DEEPSLEEP: reason = "唤醒"; break;
    case ESP_RST_BROWNOUT: reason = "低压"; break;
    default: break;
  }
  if (reason) snprintf(line, sizeof(line), "复位:%s", reason);
  else snprintf(line, sizeof(line), "复位:%d", static_cast<int>(resetReason));
  disp.drawText(98, 35, line, INK);
  snprintf(line, sizeof(line), "堆内存:%u KB", static_cast<unsigned>(ESP.getFreeHeap() / 1024));
  disp.drawText(6, 50, line, INK);
  disp.drawTextWrapped2Lines(4, 62, 152, 26, vocab.packName, Col::CYAN);
  if (storageReadOnly) {
    disp.drawTextCentered(87, "只读:本次学习不写盘", WARN);
    disp.drawTextCentered(101, "用电脑USB导出/修复", INK);
  }
  disp.drawTextCentered(114, "长按A+B自检", MUTED);
  if (!storageReadOnly) disp.drawText(4, 114, "A校准", MUTED);
  disp.drawText(128, 114, "B返回", MUTED);
}

void renderFactoryQa() {
  using namespace CommercialCol;
  drawCommercialHeader("出厂硬件自检");
  if (qaStep == 0) {
    static constexpr uint16_t COLORS[] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    for (int i = 0; i < 4; ++i) disp.fillRect(i * 40, 18, 40, 89, COLORS[i]);
    disp.drawTextCentered(113, "颜色正常按A", MUTED);
    return;
  }
  if (qaStep == 1) {
    static constexpr const char* LABELS[] = {"上", "下", "左", "右", "A", "B"};
    static constexpr uint8_t KEYS[] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B};
    static_assert(sizeof(LABELS) / sizeof(LABELS[0]) == BTN_COUNT);
    disp.drawTextCentered(23, "逐个按下六个键", INK);
    for (uint8_t i = 0; i < BTN_COUNT; ++i) {
      const int x = 11 + (i % 3) * 48;
      const int y = 41 + (i / 3) * 31;
      const bool pressed = qaKeys & (1u << KEYS[i]);
      disp.fillRoundRect(x, y, 42, 26, pressed ? Col::DARK_GREEN : CARD);
      disp.roundRect(x, y, 42, 26, pressed ? PASS : Col::BORDER);
      disp.drawText(x + (42 - disp.measureUtf8(LABELS[i])) / 2, y + 7, LABELS[i], pressed ? Col::WHITE : INK);
    }
    disp.drawTextCentered(113, "长按B退出", MUTED);
    return;
  }
  char line[32];
  disp.drawText(6, 23, "屏幕/按键", INK);
  disp.drawText(122, 23, "PASS", PASS);
  disp.drawText(6, 39, "蜂鸣器三音", INK);
  disp.drawText(122, 39, qaBuzzerRunning ? "..." : qaBuzzerOk ? "PASS" : "FAIL",
                qaBuzzerRunning ? ACCENT : qaBuzzerOk ? PASS : WARN);
  snprintf(line, sizeof(line), "光敏ADC %d", sensorLight);
  disp.drawText(6, 55, line, INK);
  const bool lightOk = sensorLight > 0 && sensorLight < 4095;
  disp.drawText(122, 55, lightOk ? "PASS" : "CHECK", lightOk ? PASS : WARN);
  snprintf(line, sizeof(line), "NTC %d", sensorTempAdc);
  const int adcWidth = disp.measureUtf8(line);
  disp.drawText(6, 71, line, INK);
  if (sensorTempValid) {
    snprintf(line, sizeof(line), "%.1fC", sensorTempC);
    disp.drawText(12 + adcWidth, 71, line, Col::CYAN);
  }
  disp.drawText(122, 71, sensorTempValid ? "PASS" : "CHECK", sensorTempValid ? PASS : WARN);
  if (deviceMacValid) snprintf(line, sizeof(line), "Wi-Fi MAC %02X%02X", deviceMac[4], deviceMac[5]);
  else strcpy(line, "Wi-Fi MAC --");
  disp.drawText(6, 87, line, INK);
  disp.drawText(122, 87, deviceMacValid ? "PASS" : "FAIL", deviceMacValid ? PASS : WARN);
  disp.drawTextCentered(113, "A重播 长按B退出", MUTED);
}

void renderResetConfirm(uint32_t now) {
  using namespace CommercialCol;
  drawCommercialHeader("清空存档");
  disp.drawTextCentered(28, "将清空宠物/词盒/宝物", WARN);
  disp.drawTextCentered(46, "已装词书文件保留", INK);
  drawCommercialChoice(7, 68, 62, "取消", !resetConfirmation.selected());
  drawCommercialChoice(78, 68, 75, "确认清空", resetConfirmation.selected());
  if (resetConfirmation.selected()) {
    const uint32_t held = min(resetConfirmation.heldMs(now), wp_commercial::CONFIRM_HOLD_MS);
    const uint32_t percent = held * 100 / wp_commercial::CONFIRM_HOLD_MS;
    drawProgressBar(20, 95, 120, 7, percent, WARN, CARD);
  }
  disp.drawTextCentered(113, resetConfirmation.selected() ? "长按A 1.5秒清空" : "右键选择  B返回", MUTED);
}

void renderStats(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  const char* titles[] = {"每日任务", "成长与词盒", "图鉴", "设置与设备"};
  disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
  disp.hline(0, 16, SCREEN_W, Col::BORDER);
  disp.drawText(4, 2, titles[statsPage], Col::YELLOW);
  char pg[10];
  snprintf(pg, sizeof(pg), "<%d/4>", statsPage + 1);
  disp.drawAsciiStr(122, 4, pg, Col::CYAN, 1);

  if (statsPage == 0) {
    for (int i = 0; i < 3; ++i) {
      const int y = 20 + i * 21;
      const bool done = (g35.questBits & (1u << i)) != 0;
      const uint8_t id = g35.questId[i];
      disp.fillRoundRect(4, y, 152, 18, Col::PANEL_CARD);
      disp.drawText(8, y + 3, QUEST_NAMES[id], done ? Col::GREEN : Col::CREAM);
      char counter[12];
      snprintf(counter, sizeof(counter), "%u/%u", g35.questProg[i], wp_growth::QUEST_TARGET[id]);
      disp.drawAsciiStr(127, y + 6, counter, done ? Col::GREEN : Col::GOLD);
    }
    char line[40];
    snprintf(line, sizeof(line), "连胜%u 纪录%u", g35.perfectStreak, g35.bestPerfectStreak);
    disp.drawText(8, 86, line, Col::CYAN);
    snprintf(line, sizeof(line), "护盾%u 鱼干%u/30", gp3.v35.streakShields, g35.fishToday);
    disp.drawText(8, 102, line, Col::GOLD);
  } else if (statsPage == 1) {
    char line[44];
    snprintf(line, sizeof(line), "陪伴D%u %s", g35.companionDays, wp_growth::companionTitle(g35.companionDays));
    disp.drawText(6, 17, line, Col::GREEN);
    snprintf(line, sizeof(line), "GP%lu", (unsigned long)g35.gp);
    disp.drawAsciiStr(154 - static_cast<int>(strlen(line)) * 6, 20, line, Col::GOLD, 1);
    snprintf(line, sizeof(line), "0[%s] 1[%s] 2[%s] 3[%s]", slotStar(0), slotStar(1), slotStar(2), slotStar(3));
    disp.drawText(6, 31, line, Col::CYAN);
    snprintf(line, sizeof(line), "牌%lu", (unsigned long)g35.plaqueLevel);
    disp.drawText(154 - disp.measureUtf8(line), 31, line, Col::GOLD);
    const uint16_t seen = engine.countWordsInBoxAtLeast(1);
    const auto plan = wp_commercial::estimateBookPlan(engine.vocabCount, seen, engine.countUnansweredDueWords(),
                                                     engine.dailyNewLimit(), engine.cfg.newPerDay);
    if (!plan.unseen) strcpy(line, "首轮已完成!");
    else if (plan.pausedForReview) {
      snprintf(line, sizeof(line), "首轮%u/%u %s", seen, engine.vocabCount,
               plan.due ? "先清复习" : "新词已满");
    } else {
      snprintf(line, sizeof(line), "首轮%u/%u 约%u天", seen, engine.vocabCount, plan.learningDays);
    }
    disp.drawText(6, 45, line, Col::CREAM);
    disp.fillRoundRect(4, 59, 152, 28, Col::PANEL_CARD);
    disp.roundRect(4, 59, 152, 28, Col::BORDER);
    uint16_t bCnt[8]{};
    for (uint16_t i = 0; i < vocab.wordCount; ++i) bCnt[engine.words[i].box & 7]++;
    for (int b = 0; b < 8; ++b) {
      int bx = 11 + b * 18;
      int barH = min<int>(14, (bCnt[b] * 14 + 29) / (b == 0 ? 300 : 80));
      if (bCnt[b] > 0 && barH < 2) barH = 2;
      uint16_t col = (b == 0) ? Col::WARM_GRAY : (b <= 2 ? Col::ORANGE : (b <= 4 ? Col::CYAN : Col::GREEN));
      disp.fillRect(bx, 76 - barH, 10, barH, col);
      char num[4]; snprintf(num, sizeof(num), "%d", b);
      disp.drawAsciiStr(bx + 2, 78, num, Col::CREAM, 1);
    }
    const auto island = IslandProgress::calculate(shelf[vocab.activePackId].box2, engine.vocabCount);
    snprintf(line, sizeof(line), "%02u%s %u/50", island.islandNo, island.name, island.progressInIsland);
    disp.fillRect(11, 93, 3, 3, Col::GREEN);
    disp.fillRect(8, 96, 9, 2, Col::GREEN);
    disp.hline(9, 98, 7, Col::GOLD);
    disp.hline(7, 100, 11, Col::CYAN);
    disp.drawText(22, 91, line, Col::CYAN);
    drawProgressBar(7, 106, 146, 8, island.progressInIsland * 2, Col::CYAN, Col::PANEL_CARD);
  } else if (statsPage == 2 && codexTab) {
    drawRewardCodex();
  } else if (statsPage == 2) {
    uint16_t totalTamed = gp3.countTamedWords(engine);
    const auto& slot = shelf[vocab.activePackId];
    char count[40];
    snprintf(count, sizeof(count), "普通%u 闪光%u 传说%u", totalTamed - slot.rare, slot.rare - slot.legendary, slot.legendary);
    disp.drawTextCentered(20, count, Col::CYAN);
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
      disp.fillRoundRect(6, 36, 148, 72, Col::PANEL_CARD);
      disp.roundRect(6, 36, 148, 72, Col::CYAN);
      const uint8_t rarity = wp_growth::monsterRarity(engine.words[foundWord].box);
      drawWordMonster(disp, 18, 44, w.en, w.posId, 1, 1, false, true, now, 2, rarity);
      disp.drawAsciiFitCentered(54, 39, 94, 18, w.en, Col::WHITE, 2);
      disp.drawIpaCentered(54, 57, 94, w.ipa, Col::CYAN);
      disp.drawTextWrapped2Lines(56, 66, 94, 24, w.cnFull, Col::YELLOW);
      char meta[32];
      snprintf(meta, sizeof(meta), "Box%u %d/%u %s", engine.words[foundWord].box, targetIdx + 1, totalTamed,
               rarity == 2 ? "[传说]" : rarity == 1 ? "[闪光]" : "");
      disp.drawText(14, 92, meta, Col::GREEN);
    }
    disp.drawTextCentered(113, "A切图鉴 上下浏览", Col::WARM_GRAY);
  } else {
    using namespace wp_commercial;
    char packItem[36], newItem[24];
    snprintf(packItem, sizeof(packItem), "切换词书 %u[%s]", vocab.activePackId, slotStar(vocab.activePackId));
    snprintf(newItem, sizeof(newItem), "每日新词:%u", engine.cfg.newPerDay);
    const char* items[SETTINGS_COUNT] = {
      engine.cfg.sound ? "声音:开" : "声音:静音",
      packItem,
      newItem,
      focusMode() ? "模式:专注" : "模式:萌宠",
      "连接伴侣",
      "桌面词卡时钟",
      r37.flags & wp_rewards::LIGHT_TOUCH_OFF ? "光敏抚摸:关" : "光敏抚摸:开",
      r37.flags & wp_rewards::RECALL_MODE_ON ? "高盒先回想:开" : "高盒先回想:关",
      "关于与自检",
      "清空存档..."
    };
    const int startIdx = max(0, min(menuIdx - 1, SETTINGS_COUNT - 4));
    for (int r = 0; r < 4; ++r) {
      const int i = startIdx + r;
      drawCommercialChoice(5, 22 + r * 21, 150, items[i], i == menuIdx);
    }
    disp.drawTextCentered(113, "上下选 A进 左右翻", CommercialCol::MUTED);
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
  if (sensorTempValid) snprintf(line, sizeof(line), "温度: %.1f C", sensorTempC);
  disp.drawText(5, 57, sensorTempValid ? line : "温度: 暂无读数", Col::CREAM);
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
  disp.drawAsciiStr(12, 39, wifiPortal.ssid(), Col::YELLOW, 1);
  char password[24];
  snprintf(password, sizeof(password), "密码: %s", wifiPortal.password());
  disp.drawText(12, 52, password, Col::YELLOW);
  disp.drawAsciiStr(12, 69, "http://192.168.4.1", Col::GREEN, 1);

  char cli[28];
  snprintf(cli, sizeof(cli), "已连接设备: %d", wifiPortal.clientCount());
  disp.drawText(12, 86, beforeDeadline(now, speechUntil) ? speechText : cli, Col::CREAM);

  disp.drawTextCentered(112, "按B关闭热点返回", Col::ORANGE);
}

void renderMulti(uint32_t now) {
  disp.clear(Col::PANEL_BG);
  if (ms.mode == MULTI_LOBBY) {
    disp.fillRect(0, 0, SCREEN_W, 15, Col::PANEL_CARD);
    disp.drawTextCentered(2, "ESP-NOW 双机联机", Col::CYAN);

    if (multi.peerFound()) {
      drawPetWithBranch(disp, 48, 66, engine.pet.stage, engine.pet.branch, ANIM_HAPPY, now, 2, 0, nullptr, r37.skinEquipped);
      drawFriendKitty(disp, 96, 62, multi.peerStage(), multi.peerBranch(), now);
      char pbuf[24];
      snprintf(pbuf, sizeof(pbuf), "已发现掌机 #%04X", multi.peerTag());
      disp.drawTextCentered(72, pbuf, Col::GREEN);
      disp.drawTextCentered(88, "A:5题抢答  右:串门赠礼", Col::YELLOW);
    } else {
      drawPetWithBranch(disp, 80, 66, engine.pet.stage, engine.pet.branch, ANIM_IDLE, now, 2, 0, nullptr, r37.skinEquipped);
      disp.drawTextCentered(78, ms.notice, Col::CYAN);
    }
    disp.drawTextCentered(112, "按B断开联机返回", Col::WARM_GRAY);
  } else if (ms.mode == MULTI_DUEL) {
    disp.fillRect(0, 0, SCREEN_W, 11, Col::PANEL_CARD);
    const uint32_t elapsed = now - qv.questionShownAt;
    const uint32_t seconds = elapsed >= wp_duel::ANSWER_MS ? 0 : (wp_duel::ANSWER_MS - elapsed + 999) / 1000;
    char hdr[40];
    snprintf(hdr, sizeof(hdr), "%u/5 我:%u 友:%u %lus", ms.round + 1, ms.myScore, ms.peerScore,
             static_cast<unsigned long>(seconds));
    disp.drawText(3, 0, hdr, Col::YELLOW);
    disp.fillRect(0, 11, SCREEN_W, 29, Col::PANEL_BG);
    disp.hline(0, 40, SCREEN_W, Col::BORDER);
    disp.drawAsciiFitCentered(4, 13, 152, 25, qv.promptText, Col::WHITE, 2);
    drawCrossAnswerCards(now);
    juice.drawQuizBottomBar(disp, encodePetStage(engine.pet.stage, r37.skinEquipped), now, false, (ms.round + 1) * 20, qv.statusMsg, qv.statusCol);
  } else {
    disp.fillRect(0, 0, SCREEN_W, 16, Col::PANEL_CARD);
    if (ms.duelScored) {
      disp.drawTextCentered(2, ms.myScore > ms.peerScore ? "抢答胜利!" :
          (ms.myScore == ms.peerScore ? "抢答平局" : "再接再厉!"), Col::YELLOW);
      char sc[28];
      snprintf(sc, sizeof(sc), "最终比分  %u : %u", ms.myScore, ms.peerScore);
      disp.drawTextCentered(54, sc, Col::CYAN);
      snprintf(sc, sizeof(sc), "奖励鱼干: +%u", ms.fishEarned);
      disp.drawTextCentered(74, sc, Col::GREEN);
    } else {
      disp.drawTextCentered(54, "连接中断,本局未计分", Col::YELLOW);
    }
    disp.drawTextCentered(104, "按A回大厅  B退出", Col::CREAM);
  }
}

void renderEvolve(uint32_t now) {
  disp.clear(Col::SKY_NIGHT);
  const uint32_t elapsed = now - evolveStartMs;
  const bool hatching = evolveFromStage == 0 && evolveToStage == 1;
  if (hatching && elapsed < 600) {
    static constexpr int8_t Shake[] = {-4, 5, -7, 7, -3, 5};
    const int x = 64 + Shake[(elapsed / 42) % (sizeof(Shake) / sizeof(Shake[0]))];
    const int y = 50 - (elapsed / 84 % 2) * 2;
    drawPixelArt(disp, x, y, SPR_EGG, 16, 16, 2, 0);
    const auto crack = [&](int x0, int y0, int x1, int y1) {
      disp.drawLine(x + x0, y + y0, x + x1, y + y1, WordPetArt::Ink);
      disp.drawLine(x + x0, y + y0 + 1, x + x1, y + y1 + 1, Col::GOLD);
    };
    crack(6, 12, 10, 14);
    crack(10, 14, 13, 8);
    crack(13, 8, 17, 10);
    crack(15, 23, 19, 18);
    crack(19, 18, 22, 21);
    crack(22, 21, 27, 16);
  } else if (hatching) {
    const int burstAge = static_cast<int>(elapsed - 600);
    if (burstAge < 590) {
      static constexpr int8_t Rays[][2] = {
        {-51, -5}, {-44, -26}, {-29, -37}, {-9, -44}, {14, -40},
        {37, -33}, {51, -13}, {45, 17}, {-39, 19}
      };
      if (burstAge < 100) disp.fillCircle(80, 64, 22, Col::CREAM);
      for (const auto& ray : Rays) {
        const int x = 80 + ray[0] / 3 + ray[0] * burstAge / 800;
        const int y = 64 + ray[1] / 3 + ray[1] * burstAge / 800;
        if (burstAge < 390) drawPixelArt(disp, x - 3, y - 3, ICON_STAR, 7, 7, 1, 3);
        else WordPetArt::sparkle(disp, x, y, Col::GOLD);
      }
    }
    drawOwnPet(80, 82, evolveToStage, ANIM_HAPPY, now);
  } else {
    for (int i = 0; i < 12; ++i) {
      int sx = (i * 37 + (now / 40)) % (SCREEN_W - 8);
      int sy = (i * 23 + (i % 3) * 15) % (SCREEN_H - 20);
      if (((now / 150) + i) % 2 == 0) drawPixelArt(disp, sx, sy, ICON_STAR, 7, 7, 1, 3);
    }
    const bool flashOld = elapsed < 1200 && (now / 120 % 2) == 0;
    drawOwnPet(80, 82, flashOld ? evolveFromStage : evolveToStage, ANIM_HAPPY, now);
  }
  disp.drawTextCentered(8, "恭喜!宠物进化啦!", Col::YELLOW);

  if (!hatching || elapsed >= 600) {
    char msg[36];
    snprintf(msg, sizeof(msg), "新形态: %s", getBranchName(engine.pet.branch, evolveToStage));
    disp.drawTextCentered(90, msg, Col::CYAN);
  }
  if (elapsed > 1200) disp.drawTextCentered(110, "按A继续冒险", Col::CREAM);
}

// ---------------- Logic Handlers ----------------
void loadDeskWord() {
  deskWord = {};
  if (vocab.wordCount) vocab.getWord(deskSaver.index(), deskWord);
}

void resetDeskCards(uint32_t now) {
  deskPackId = vocab.activePackId;
  deskPackCrc = vocab.packCrc;
  deskSaver.begin(engine.words, vocab.wordCount, now);
  loadDeskWord();
}

void renderDeskScreen(uint32_t now) {
  char clock[16];
  const char* stageName = nullptr;
  if (epochSyncedThisBoot) {
    const int32_t localMinutes = static_cast<int32_t>(currentEpoch(now) / 60) + currentTimezone();
    const int minute = (localMinutes % 1440 + 1440) % 1440;
    snprintf(clock, sizeof(clock), "%02d:%02d", minute / 60, minute % 60);
  } else {
    snprintf(clock, sizeof(clock), "DAY %u", engine.day.studyDay);
    stageName = getBranchName(engine.pet.branch, engine.pet.stage);
  }
  const char* meaning = nullptr;
  if (deskSaver.flipped()) meaning = deskWord.cnFull[0] ? deskWord.cnFull : deskWord.cnShort;
  juice.drawScreensaver(disp, encodePetStage(engine.pet.stage, r37.skinEquipped), now,
                        clock, stageName, deskWord.en, deskWord.pos, deskWord.ipa, meaning);
  disp.show(now);
}

void enterScreensaver(uint32_t now) {
  flushDirtySaves(now);
  lightNight.reset();
  curScreen = SCR_SCREENSAVER;
  input.lockCross(now, 0);
  resetDeskCards(now);
  renderDeskScreen(now);
}

void exitScreensaver() {
  curScreen = SCR_HOME;
  lightTouch.reset();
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
    statsPage = 3; menuIdx = 0; curScreen = SCR_STATS;
    return;
  }
  if (input.justPressed(BTN_UP)) {
    sfx.playSelect();
    if (storageReadOnly) {
      enterAbout(SCR_HOME);
      return;
    }
    statsPage = 0;
    curScreen = SCR_STATS;
    return;
  }
  if (input.justPressed(BTN_DOWN)) petKitty(now);
  if (input.justPressed(BTN_A)) {
    sfx.playSelect();
    if (homeTab == 0) beginDailyExpedition(now, true);
    else if (homeTab == 1) { practiceIdx = 0; speechUntil = 0; curScreen = SCR_PRACTICE; }
    else if (homeTab == 2) { prepareRewardDay(); curScreen = SCR_SHOP; shopIdx = 0; }
    else { curScreen = SCR_STATS; statsPage = 1; }
    return;
  }

  if (now - lastActiveMs >= SCREENSAVER_IDLE_MS) {
    enterScreensaver(now);
    return;
  }

  if (!beforeDeadline(now, speechUntil) && now - lastBubbleMs > 5000) {
    lastBubbleMs = now;
    uint16_t due = engine.countUnansweredDueWords();
    if (engine.pet.flags & PET_FLAG_IN_BOX) setSpeech("去找遗忘的单词了...", 4000);
    else if (!focusMode() && gp3.isBossReady(engine)) setSpeech("7日魔王来啦!快去打!", 4000);
    else if (engine.pet.hunger < 30) setSpeech("肚子饿了,快去远征!", 4000);
    else if (due > 0) { char b[40]; snprintf(b, sizeof(b), "有%u个词待复习!", due); setSpeech(b, 4000); }
    else if (isNightMode) setSpeech("天黑啦,晚安喵~", 4000);
    else {
      static const char* const Q[] = {"一起远征背词吧!", "今天也要加油喵!", "想吃小鱼干~", "元气满满喵!"};
      setSpeech(Q[esp_random() % 4], 3500);
    }
  }
}

void handleNewIntro(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack(); engine.cancelExpedition(); returnHomeFromExpedition(now); return;
  }
  if (input.justPressed(BTN_A)) {
    sfx.playSelect(); engine.markIntroSeen(); prepareCurrentQuestion(now);
  }
}

void handleCharm(uint32_t now) {
  if (input.justPressed(BTN_B)) roundCharm.charm = CHARM_NONE;
  else if (input.justPressed(BTN_LEFT)) roundCharm.charm = charmChoices[0];
  else if (input.justPressed(BTN_DOWN) || input.justPressed(BTN_A)) roundCharm.charm = charmChoices[1];
  else if (input.justPressed(BTN_RIGHT)) roundCharm.charm = charmChoices[2];
  else return;
  sfx.playSelect();
  prepareCurrentQuestion(now);
}

void applyQuizChoice(uint8_t slot, bool isDontKnow, uint32_t now) {
  qv.answered = true;
  qv.wasDontKnow = isDontKnow;
  qv.chosenSlot = slot;
  qv.answeredAt = now;

  const uint32_t answerMs = now - qv.questionShownAt;
  roundAnswerMs += answerMs;
  if (!isDontKnow && answerMs) {
    gp3.recordAnswerTime(min<uint32_t>(15000, answerMs));
    gp3Dirty = true;
  }

  const bool daily = engine.mode == WordPetEngine::DAILY_EXPEDITION;
  const ExpeditionItem& item = *engine.currentItem();
  const bool requeue = item.isRequeue;
  const bool isNew = item.isNew || item.requeuedFromNew;
  const WordState before = engine.words[qv.wordIdx];
  const bool correct = (!isDontKnow) && (slot == qv.correctSlot);
  const bool shielded = daily && (roundCharm.shieldMistake(correct) || roundBuff.shieldMistake(correct));
  const bool wasFever = beforeDeadline(now, qv.feverUntil);
  const AnswerOutcome out = engine.submitAnswer(correct, qv.qType, isDontKnow, shielded,
                                                 roundCharm.comboBonus(correct, answerMs));
  const WordState& after = engine.words[qv.wordIdx];
  const uint8_t earnedGp = wp_growth::addPromotion(g35, before.box, after.box);
  g35Dirty |= earnedGp != 0;
  if (before.box != after.box || before.lapses != after.lapses || before.hist != after.hist) updateActiveSlotBoxes();
  qv.wasCorrect = out.correct;
  qv.shownCombo = out.combo;

  BranchPerks perks = getBranchPerks(engine.pet.branch);
  if (out.feverTriggered) {
    qv.feverUntil = deadlineAfter(now, perks.feverDurationMs + (roundBuff.cake ? 5000 : 0));
  }
  const bool chestResolved = qv.treasureBit && (!correct || out.promoted) &&
                             !(r37.dailyBits & qv.treasureBit);
  const bool critical = daily && wp_rewards::feverPromotion(r37, wasFever, out.promoted);
  if (chestResolved || critical) {
    const uint8_t bonus = (chestResolved ? earnedGp : 0) + critical;
    g35.gp += min<uint32_t>(bonus, UINT32_MAX - g35.gp);
    r37Dirty = g35Dirty = true;
  }
  uint8_t treasureFish = 0;
  if (chestResolved) {
    treasureFish = wp_rewards::settleTreasure(r37, qv.treasureBit, out.promoted, engine, g35);
    engine.summary.fishEarned += treasureFish;
    qv.treasureBit = 0;
  }
  if (out.promoted) engine.pet.exp = min<uint32_t>(UINT16_MAX, uint32_t{engine.pet.exp} + perks.promotionBonusExp);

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

    qv.feverCorrect = beforeDeadline(now, qv.feverUntil);
    int popVal = out.fishGained > 0 ? out.fishGained : (out.expGained > 0 ? out.expGained : 1);
    juice.triggerHit(SLOT_CX[slot], SLOT_CY[slot], popVal, out.combo, qv.feverCorrect, now);

    if (out.monsterDefeated) {
      juice.triggerShatter(145, 24, qv.wordIdx == nemesisWordIdx ? NEMESIS_COLOR : Col::GOLD, now);
      if (out.fishGained > 0) snprintf(qv.statusMsg, sizeof(qv.statusMsg), "驯服词怪! +%u鱼", out.fishGained);
      else snprintf(qv.statusMsg, sizeof(qv.statusMsg), requeue ? "补练通过!" : "驯服词怪!");
    } else {
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "命中! 怪血:%u", qv.shownHp);
    }
    qv.statusCol = Col::GREEN;

  } else {
    if (!shielded) qv.feverUntil = 0;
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

  if (shielded) {
    strcpy(qv.statusMsg, "护盾保住连击!");
    qv.statusCol = Col::CYAN;
  }
  if (chestResolved) {
    if (!correct) strcpy(qv.statusMsg, "宝箱怪逃跑了");
    else if (r37.treasureOwned == wp_rewards::ALL_TREASURES) {
      snprintf(qv.statusMsg, sizeof(qv.statusMsg), "GP加倍 +%u鱼", treasureFish);
    } else {
      strcpy(qv.statusMsg, "GP加倍 碎片+1");
    }
  } else if (critical) {
    strcpy(qv.statusMsg, "FEVER GP+1");
    qv.statusCol = Col::GOLD;
  }
  if (out.correct) {
    if (out.feverTriggered || (out.combo && out.combo % 5 == 0)) sfx.playComboStep(out.combo, out.feverTriggered);
    else if (chestResolved) sfx.playChest();
    else if (out.combo == 1 && out.monsterDefeated) sfx.playMonsterDefeat();
    else sfx.playComboStep(out.combo);
    if (FlowCrit::isFastCrit(isNew, qv.recallHiddenUsed, answerMs)) {
      ++roundFastCrits;
      juice.triggerSlash(now);
      sfx.playFastCrit(true);
    }
    if (roundCharm.luckyReward(true, engine.summary.answered)) {
      engine.pet.mood = min<int>(100, engine.pet.mood + 3);
      juice.triggerStarRain(now);
      strcpy(qv.statusMsg, "星光雨 心情+3");
      qv.statusCol = Col::GOLD;
    }
    if (qv.wordIdx == nemesisWordIdx && out.promoted) {
      juice.triggerStarRain(now);
      strcpy(qv.statusMsg, "宿敌讨伐成功!");
      qv.statusCol = Col::GOLD;
    }
  }
  if (daily && out.correct) {
    trackQuest(wp_growth::COMBO, out.combo, true);
    if (requeue && out.monsterDefeated) trackQuest(wp_growth::REVENGE);
    if (qv.qType == Q_FILL_BLANK) trackQuest(wp_growth::FILL);
    if (answerMs <= 2000) trackQuest(wp_growth::QUICK);
  }
  if (engine.expeditionFinished && daily) {
    dailySummaryDay = engine.day.studyDay;
    engine.summary.fishEarned += wp_growth::completeRound(engine, g35);
    g35Dirty = true;
    trackQuest(wp_growth::ROUND);
    if (uint32_t{engine.summary.correct} * 100 >= uint32_t{engine.summary.answered} * 90) {
      trackQuest(wp_growth::ACCURACY);
    }
  }
  const uint8_t oldStage = engine.pet.stage;
  if (earnedGp || (engine.expeditionFinished && daily)) updateGrowthStage();
  if (oldStage < engine.pet.stage) {
    evolveFromStage = oldStage;
    evolveToStage = engine.pet.stage;
    evolveReturnScreen = engine.expeditionFinished ? SCR_SUMMARY : SCR_QUIZ;
    qv.evolutionPending = true;
  }
  storage.markDirty();
  if (engine.expeditionFinished) {
    uint16_t rare = 0, legendary = 0;
    for (const auto& slot : shelf) {
      rare += slot.rare;
      legendary += slot.legendary;
    }
    if (rare > g35.shinyAnnounced) {
      roundNewShiny = rare - g35.shinyAnnounced;
      g35.shinyAnnounced = rare;
      g35Dirty = true;
    }
    if (legendary > g35.legendaryAnnounced) {
      roundNewLegendary = legendary - g35.legendaryAnnounced;
      g35.legendaryAnnounced = legendary;
      g35Dirty = true;
    }
    const uint32_t epoch = currentEpoch(now);
    DayLogEntry logE{
      engine.day.studyDay, epoch,
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.answered)),
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.correct)),
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.newLearned)),
      static_cast<uint8_t>(min<uint16_t>(255, engine.summary.promoted))
    };
    if (!storageReadOnly) dayLog.appendToFile(logE);
  }
  flushAllSaves(now, engine.expeditionFinished || chestResolved);
}

void handleQuiz(uint32_t now) {
  if (!qv.evolutionPending && input.justPressed(BTN_B)) {
    if (qv.recallHidden || (qv.exitRequested && now - qv.exitRequestedAt <= 2000)) {
      sfx.playBack(); engine.cancelExpedition(); returnHomeFromExpedition(now); return;
    }
    qv.exitRequested = true;
    qv.exitRequestedAt = now;
    return;
  }
  if (qv.exitRequested && now - qv.exitRequestedAt <= 2000) return;
  qv.exitRequested = false;
  if (qv.recallHidden) {
    if (input.justPressed(BTN_A)) {
      qv.recallHidden = false;
      qv.questionShownAt = now;
      input.lockCross(now, 200);
      sfx.playSelect();
    }
    return;
  }
  const bool pressedA = now - qv.questionShownAt >= 400 && input.justPressed(BTN_A);
  if (qv.answered) {
    const bool pressedDirection = input.justPressed(BTN_UP) || input.justPressed(BTN_DOWN) ||
                                  input.justPressed(BTN_LEFT) || input.justPressed(BTN_RIGHT);
    if (FlowTiming::advanceAnswer(qv.wasCorrect, qv.feverCorrect, now - qv.answeredAt,
                                 qv.feverCorrect ? input.justPressed(BTN_A) : pressedA, pressedDirection)) {
      if (qv.evolutionPending) {
        qv.evolutionPending = false;
        evolveStartMs = now;
        curScreen = SCR_EVOLVE;
        sfx.playEvolve();
      } else if (engine.expeditionFinished) {
        sfx.playChest();
        flushDirtySaves(now);
        enterSummary(now);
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
    if (input.justPressed(BTN_LEFT)) applyQuizChoice(qv.correctSlot, true, now);
    else if (pressedA) applyQuizChoice(static_cast<uint8_t>(qv.listCursor), false, now);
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
  if (input.justPressed(BTN_B) && boss.phase != BossPhase::BOSS_WON) {
    sfx.playBack(); gp3.exitBoss(boss); flushDirtySaves(now); curScreen = SCR_HOME; return;
  }

  // Live 50ms light-sensor dodge polling during Boss charge!
  const bool manualDodge = input.justPressed(BTN_A) && gp3.triggerManualDodge(boss, now);
  if (manualDodge || gp3.updateLightDodge(boss, sensorLight, now, lightSampleSeq)) {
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
    if ((now - qv.answeredAt >= 750) || input.justPressed(BTN_A) ||
        (boss.phase == BossPhase::BOSS_WON && input.justPressed(BTN_B))) {
      if (boss.phase == BossPhase::BOSS_WON) {
        const bool weekly = boss.chestDropped;
        const uint8_t drop = gp3.claimBossChest(boss, wpRng);
        if (drop & GameplayV3::CHEST_DECO_FLAG) setSpeech("魔王胜利!鱼和摆件!", 4000);
        else if (weekly) setSpeech("击败魔王!奖励15鱼!", 4000);
        else setSpeech("魔王练手通关!", 3000);
        sfx.playChest();
        setPetAnim(ANIM_HAPPY, 3000);
        gp3Dirty = true;
        storage.markDirty();
        flushDirtySaves(now);
        curScreen = SCR_HOME;
        startBox(now);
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
    if (boss.chestDropped) {
      g35Dirty |= wp_rewards::grantBox(r37, engine, g35) != 0;
      r37Dirty = true;
      flushAllSaves(now, true);
    }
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
    sprint.fishEarned = grantMiniFish(sprint.score / 3);
    sfx.playChest();
    if (sprint.total) trackQuest(wp_growth::MINI);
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
        if (syl.cleared % 3 == 0) grantMiniFish(1);
        sfx.playMonsterDefeat();
        if (syl.cleared == 1) trackQuest(wp_growth::MINI);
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
  if (input.justPressed(BTN_LEFT) || input.justPressed(BTN_RIGHT)) {
    shopTab = (shopTab + (input.justPressed(BTN_LEFT) ? 2 : 1)) % 3;
    shopIdx = 0; sfx.playMove(); return;
  }
  const int count = shopItemCount();
  if (input.justPressed(BTN_UP))   { shopIdx = (shopIdx + count - 1) % count; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { shopIdx = (shopIdx + 1) % count; sfx.playMove(); }

  if (input.justPressed(BTN_A)) {
    if (shopTab == 0) {
      if (shopIdx == 0) {
        petKitty(now);
      } else if (shopIdx < 4) {
        static constexpr uint8_t PRICES[] = {2, 5, 10};
        static constexpr uint8_t HUNGER[] = {25, 45, 100};
        static constexpr uint8_t MOOD[] = {5, 15, 100};
        const uint8_t index = shopIdx - 1;
        if (engine.pet.fish < PRICES[index]) {
          sfx.playWrong(); setSpeech("鱼干不足!", 2000); return;
        }
        engine.pet.fish -= PRICES[index];
        engine.pet.hunger = min<int>(100, engine.pet.hunger + HUNGER[index]);
        engine.pet.mood = min<int>(100, engine.pet.mood + MOOD[index]);
        if (shopIdx == 3) engine.pet.exp = min<uint32_t>(UINT16_MAX, uint32_t{engine.pet.exp} + 25);
        const bool buffQueued = wp_rewards::queueSnack(r37, g35, shopIdx);
        r37Dirty |= buffQueued;
        g35Dirty = true;
        storage.markDirty();
        sfx.playEat(); setPetAnim(ANIM_EAT, 2000); setSpeech(buffQueued ? "好吃喵!" : "今日蛋糕增益已用", 2200);
        trackQuest(wp_growth::SNACK);
      } else if (shopIdx == 5) {
        if (wp_rewards::buyBox(r37, engine, g35)) {
          r37Dirty = true;
          storage.markDirty();
          flushDirtySaves(now);
          startBox(now);
        } else {
          sfx.playWrong();
          setSpeech(r37.treasureOwned == wp_rewards::ALL_TREASURES ? "宝物已集齐" :
                    wp_rewards::shopBoxAvailable(r37, engine.day.studyDay) ? "鱼干不足!" :
                    "三日只买一盒", 2200);
        }
      } else if (shopIdx == 4 && gp3.buyStreakShield(engine)) {
        sfx.playChest(); setSpeech("获得连胜护盾!", 2200);
        v35Dirty = true;
        storage.markDirty();
      } else if (shopIdx == 4 && gp3.v35.streakShields >= GameplayV3::MAX_SHIELDS) {
        sfx.playWrong(); setSpeech("护盾已满!", 2200);
      } else {
        sfx.playWrong(); setSpeech("鱼干不足,去远征!", 2200);
      }
    } else if (shopTab == 2 && shopIdx >= wp_growth::ACCESSORY_COUNT) {
      if (wp_rewards::equipSkin(r37, engine, shopIdx - wp_growth::ACCESSORY_COUNT)) {
        r37Dirty = true;
        storage.markDirty();
        sfx.playSelect();
      } else {
        setSpeech(SKIN_REQUIREMENTS[shopIdx - wp_growth::ACCESSORY_COUNT], 2200);
        sfx.playWrong();
      }
    } else if (shopTab == 2 || shopIdx == 4) {
      const bool changed = shopTab == 2 ? wp_growth::wearAccessory(engine, g35, shopIdx)
                                        : wp_growth::upgradePlaque(engine, g35);
      if (changed) {
        g35Dirty = true;
        storage.markDirty();
        sfx.playSelect();
      } else {
        sfx.playWrong();
        setSpeech(shopTab == 2 && g35.companionDays < wp_growth::ACCESSORIES[shopIdx].day ?
                  "陪伴日还没到" : "鱼干不足!", 2000);
      }
    } else {
      bool bought = false;
      if (gp3.buyOrToggleDeco(engine, static_cast<uint8_t>(shopIdx), bought)) {
        if (bought) { sfx.playChest(); setSpeech("新家具摆好啦!", 2500); }
        else { sfx.playSelect(); setSpeech("已切换摆放!", 1800); }
        gp3Dirty = true;
        storage.markDirty();
      } else {
        sfx.playWrong(); setSpeech("鱼干不足!", 2000);
      }
    }
  }
}

void handleOnboard(uint32_t now) {
  using namespace wp_commercial;
  const bool skip = input.justPressed(BTN_B);
  const bool accept = input.justPressed(BTN_A);
  if (skip || (onboardStep == 2 && accept)) {
    if (!skip) {
      engine.cfg.newPerDay = NEW_PER_DAY[onboardPace];
      c40.petNameId = onboardName;
      storage.markDirty();
    }
    c40.flags |= FTUE_DONE;
    c40Dirty = true;
    flushAllSaves(now, true);
    onboardSaveFailed = c40Dirty;
    if (onboardSaveFailed) { sfx.playWrong(); return; }
    sfx.playSelect();
    lastActiveMs = now;
    curScreen = SCR_HOME;
    if (!skip) beginDailyExpedition(now, true);
    return;
  }
  if (accept) {
    ++onboardStep;
    sfx.playSelect();
    return;
  }
  if (onboardStep == 2) return;
  const bool previous = input.justPressed(BTN_LEFT) || (onboardStep == 0 && input.justPressed(BTN_UP));
  const bool next = input.justPressed(BTN_RIGHT) || (onboardStep == 0 && input.justPressed(BTN_DOWN));
  if (previous == next) return;
  const uint8_t count = onboardStep == 0 ? PACE_COUNT : PET_NAME_COUNT;
  uint8_t& selected = onboardStep == 0 ? onboardPace : onboardName;
  selected = (selected + (previous ? count - 1 : 1)) % count;
  sfx.playMove();
}

void handlePractice(uint32_t now) {
  using namespace wp_commercial;
  if (input.justPressed(BTN_B)) { sfx.playBack(); curScreen = SCR_HOME; return; }
  const bool focus = focusMode();
  const uint8_t count = practiceCount(focus);
  if (input.justPressed(BTN_UP)) { practiceIdx = (practiceIdx + count - 1) % count; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { practiceIdx = (practiceIdx + 1) % count; sfx.playMove(); }
  if (!input.justPressed(BTN_A)) return;
  sfx.playSelect();
  switch (practiceItem(practiceIdx, focus)) {
    case FLASHCARDS:
      engine.startFlashcardDeck(vocab.wordCount, wpRng);
      cardFlipped = false;
      curScreen = SCR_CARD;
      break;
    case WEAK_FIVE:
    case FREE_PRACTICE:
      if (!beginFreePractice(practiceIdx == WEAK_FIVE, now)) curScreen = SCR_PRACTICE;
      break;
    case WEEKLY_BOSS: beginBossBattle(now); break;
    case TRUE_FALSE: beginTrueFalseSprint(now); break;
    case SYLLABLES: beginSyllablePractice(now); break;
    case MULTIPLAYER: beginMultiplayer(now); break;
    case PRACTICE_COUNT: break;
  }
}

void handleAbout(uint32_t now) {
  const bool a = input.isDown(BTN_A);
  const bool b = input.isDown(BTN_B);
  if (!aboutReady) {
    if (!a && !b) {
      aboutReady = true;
      aboutChord = aboutAPending = aboutBPending = false;
    }
    return;
  }
  if (a && b) {
    aboutChord = true;
    if (min(input.heldMs(BTN_A, now), input.heldMs(BTN_B, now)) >= wp_commercial::CONFIRM_HOLD_MS) {
      qaReady = false;
      qaStep = qaKeys = 0;
      sfx.stop();
      curScreen = SCR_FACTORY_QA;
    }
    return;
  }
  if (aboutChord) {
    if (!a && !b) aboutChord = aboutAPending = aboutBPending = false;
    return;
  }
  aboutAPending |= input.justPressed(BTN_A);
  aboutBPending |= input.justPressed(BTN_B);
  if (aboutBPending && !b) {
    sfx.playBack();
    curScreen = aboutReturnScreen;
  } else if (aboutAPending && !a) {
    aboutAPending = false;
    if (storageReadOnly) return;
    sfx.playSelect();
    lightCalStep = 0;
    curScreen = SCR_SENSOR_CAL;
    updateSensors(now, true, true);
  }
}

static constexpr uint16_t QA_TONES[] = {523, 659, 784};

void startQaBuzzer(uint32_t now) {
  qaTones = 0;
  qaToneAt = now;
  qaBuzzerOk = ledcWriteTone(PIN_SPEAKER, QA_TONES[0]) > 0;
  qaBuzzerRunning = true;
}

void handleFactoryQa(uint32_t now) {
  if (!qaReady) {
    qaReady = !input.isDown(BTN_A) && !input.isDown(BTN_B);
    return;
  }
  if (input.heldMs(BTN_B, now) >= wp_commercial::CONFIRM_HOLD_MS) {
    enterAbout(aboutReturnScreen);
    return;
  }
  if (qaStep == 0) {
    if (input.justPressed(BTN_A)) qaStep = 1;
  } else if (qaStep == 1) {
    for (uint8_t key = 0; key < BTN_COUNT; ++key) {
      if (input.justPressed(key)) qaKeys |= 1u << key;
    }
    if (qaKeys == (1u << BTN_COUNT) - 1) {
      qaStep = 2;
      startQaBuzzer(now);
    }
  } else if (input.justPressed(BTN_A)) {
    startQaBuzzer(now);
  } else if (qaBuzzerRunning && now - qaToneAt >= 220u) {
    qaToneAt = now;
    if (++qaTones < sizeof(QA_TONES) / sizeof(QA_TONES[0])) {
      qaBuzzerOk &= ledcWriteTone(PIN_SPEAKER, QA_TONES[qaTones]) > 0;
    } else {
      sfx.stop();
      qaBuzzerRunning = false;
    }
  }
}

// The marker outlives a power loss, so an interrupted reset can finish before loading progress.
static constexpr const char* RESET_MARKER = "/state/reset40";

bool removeSavedFile(const char* path) {
  return !LittleFS.exists(path) || LittleFS.remove(path);
}

bool eraseSaveKeys(const char* ns, const char* const* keys, size_t count) {
  nvs_handle_t handle;
  const esp_err_t open = nvs_open(ns, NVS_READONLY, &handle);
  if (open == ESP_ERR_NVS_NOT_FOUND) return true;
  if (open != ESP_OK) return false;
  nvs_close(handle);
  if (nvs_open(ns, NVS_READWRITE, &handle) != ESP_OK) return false;
  bool ok = true;
  for (size_t i = 0; i < count && ok; ++i) {
    const esp_err_t result = nvs_erase_key(handle, keys[i]);
    ok = result == ESP_OK || result == ESP_ERR_NVS_NOT_FOUND;
  }
  if (ok) ok = nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

bool completeSaveReset() {
  static constexpr const char* CURRENT[] = {
    "schema", "state0", "state1", "pet", "day", "stat", "cfg", "v3", "v35", "g35", "r37", "c40"
  };
  static constexpr const char* LEGACY[] = {
    "lv", "mast", "wrg", "exp", "hun", "moo", "coin", "ok", "cmb", "snd"
  };
  // Clear every numbered save path, including slots from a larger installed shelf.
  for (unsigned slot = 0; slot < 10; ++slot) {
    for (const char* ext : {"bin", "bak", "tmp"}) {
      char path[20];
      snprintf(path, sizeof(path), "/state/p%u.%s", slot, ext);
      if (!removeSavedFile(path)) return false;
    }
  }
  return removeSavedFile("/state/restore.tmp") &&
         removeSavedFile("/log/days.bin") && removeSavedFile("/log/days.tmp") &&
         eraseSaveKeys("wordpet", LEGACY, sizeof(LEGACY) / sizeof(LEGACY[0])) &&
         eraseSaveKeys("wp2", CURRENT, sizeof(CURRENT) / sizeof(CURRENT[0])) &&
         LittleFS.remove(RESET_MARKER);
}

void handleResetConfirm(uint32_t now) {
  using namespace wp_commercial;
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    curScreen = SCR_STATS;
    return;
  }
  if (input.justPressed(BTN_LEFT) || input.justPressed(BTN_RIGHT)) {
    resetConfirmation.select(!input.justPressed(BTN_LEFT));
    sfx.playMove();
    return;
  }
  if (storageReadOnly || !resetConfirmation.update(input.isDown(BTN_A), input.justPressed(BTN_A), now)) return;

  if (!LittleFS.exists("/state") && !LittleFS.mkdir("/state")) { sfx.playWrong(); return; }
  File pending = LittleFS.open(RESET_MARKER, "w");
  if (!pending) { sfx.playWrong(); return; }
  pending.close();
  if (completeSaveReset()) {
    sfx.stop();
    ESP.restart();
    return;
  }
  storageReadOnly = true;
  Serial.println("[WordPet] WARN: pending save reset will resume on reboot");
  enterAbout(SCR_STATS);
}

void handleStats(uint32_t now) {
  using namespace wp_commercial;
  if (input.justPressed(BTN_B)) { sfx.playBack(); curScreen = SCR_HOME; return; }
  if (input.justPressed(BTN_LEFT) || input.justPressed(BTN_RIGHT)) {
    statsPage = (statsPage + (input.justPressed(BTN_LEFT) ? 3 : 1)) % 4;
    sfx.playMove();
    if (statsPage == 2) trackQuest(wp_growth::CODEX);
    return;
  }

  if (statsPage == 2) {
    if (input.justPressed(BTN_A)) {
      codexTab = (codexTab + 1) % 3;
      codexCursor = 0;
      sfx.playMove();
    }
    const int count = codexTab ? 16 : max<int>(1, gp3.countTamedWords(engine));
    if (input.justPressed(BTN_UP))   { codexCursor = (codexCursor + count - 1) % count; sfx.playMove(); }
    if (input.justPressed(BTN_DOWN)) { codexCursor = (codexCursor + 1) % count; sfx.playMove(); }
    return;
  }
  if (statsPage != 3) return;

  if (input.justPressed(BTN_UP))   { menuIdx = (menuIdx + SETTINGS_COUNT - 1) % SETTINGS_COUNT; sfx.playMove(); }
  if (input.justPressed(BTN_DOWN)) { menuIdx = (menuIdx + 1) % SETTINGS_COUNT; sfx.playMove(); }
  if (!input.justPressed(BTN_A)) return;
  if (storageReadOnly && menuIdx == RESET) menuIdx = ABOUT;
  switch (menuIdx) {
    case SOUND:
      engine.cfg.sound = engine.cfg.sound ? 0 : 1;
      sfx.enabled = (engine.cfg.sound != 0);
      if (sfx.enabled) sfx.playSelect();
      else sfx.stop();
      storage.markDirty();
      flushDirtySaves(now);
      break;
    case SWITCH_BOOK:
      if (cycleInstalledPack(now)) {
        sfx.playChest();
        char msg[40];
        snprintf(msg, sizeof(msg), "已切:%s", vocab.packName);
        setSpeech(msg, 3000);
      } else {
        sfx.playWobble();
      }
      break;
    case NEW_WORDS:
      engine.cfg.newPerDay = NEW_PER_DAY[(paceIndex(engine.cfg.newPerDay) + 1) % PACE_COUNT];
      storage.markDirty();
      flushDirtySaves(now);
      sfx.playSelect();
      break;
    case STUDY_MODE:
      c40.flags ^= FOCUS_MODE;
      c40Dirty = true;
      flushDirtySaves(now);
      sfx.playSelect();
      break;
    case COMPANION:
      beginWifiPortal();
      break;
    case DESK_CLOCK:
      enterScreensaver(now);
      break;
    case LIGHT_TOUCH:
    case RECALL:
      r37.flags ^= menuIdx == LIGHT_TOUCH ? wp_rewards::LIGHT_TOUCH_OFF : wp_rewards::RECALL_MODE_ON;
      r37Dirty = true;
      storage.markDirty();
      flushDirtySaves(now);
      sfx.playSelect();
      break;
    case ABOUT:
      enterAbout(SCR_STATS);
      sfx.playSelect();
      break;
    case RESET:
      resetConfirmation.select(false);
      curScreen = SCR_RESET_CONFIRM;
      sfx.playSelect();
      break;
  }
}

void handleSensorCal(uint32_t now) {
  if (input.justPressed(BTN_B)) {
    sfx.playBack();
    enterAbout(aboutReturnScreen);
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
  lightNight.reset();
  v35Dirty = true;
  flushAllSaves(now, true);
  lightCalStep = v35Dirty ? 4 : 3;
  sfx.playSelect();
}

void handleWifi(uint32_t now) {
  wifiPortal.loop();
  if (input.justPressed(BTN_B)) {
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
    } else if ((ev.packet.type == PKT_DUEL_SCORE || ev.packet.type == MSG_SCORE_ACK) &&
               (ms.mode == MULTI_DUEL || (ms.mode == MULTI_DUEL_RESULT && ms.duelScored)) &&
               ev.packet.duelSeed == ms.seed) {
      auto& score = ms.roundScores[ev.packet.roundIdx];
      if (ev.packet.type == MSG_SCORE_ACK) {
        score.acknowledge(ev.packet.answerMs);
      } else if (score.receive(ev.packet.answerMs)) {
        multi.sendDuelScore(ev.packet.roundIdx, ev.packet.answerMs, true);
        if (ms.mode == MULTI_DUEL && ev.packet.roundIdx == ms.round &&
            !qv.answered && score.peerAnswer != wp_duel::NO_SCORE) {
          snprintf(qv.statusMsg, sizeof(qv.statusMsg), "对手已答对!");
          qv.statusCol = Col::ORANGE;
        }
      }
    } else if (ev.packet.type == PKT_VISIT_GIFT) {
      friendActive = true;
      friendStage = ev.packet.stage;
      friendBranch = ev.packet.branch;
      friendUntilMs = deadlineAfter(now, 120000);
      const uint8_t granted = grantMiniFish(2);
      sfx.playChest();
      snprintf(ms.notice, sizeof(ms.notice), "好友串门! +%u鱼干!", granted);
    }
  }

  if (input.justPressed(BTN_B)) {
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
    auto& score = ms.roundScores[ms.round];
    const auto status = score.status(now, multi.lastPeerMessageMs(), elapsed);
    if (status == wp_duel::INTERRUPTED) {
      ms.mode = MULTI_DUEL_RESULT;
      sfx.playBack();
      return;
    }
    if (elapsed >= wp_duel::ANSWER_MS + DUEL_SETTLE_MS && status == wp_duel::CONFIRMED) {
      nextDuelRound(now);
      return;
    }
    if (!score.localSent && elapsed >= wp_duel::ANSWER_MS) {
      score.send(wp_duel::NO_SCORE, now);
      multi.sendDuelScore(ms.round, score.localAnswer);
    } else if (score.retryDue(now)) {
      multi.sendDuelScore(ms.round, score.localAnswer);
    }
    if (qv.answered || elapsed >= wp_duel::ANSWER_MS) return;
    bool wobble = false;
    int8_t dir = pollQuizSlot(now, wobble);
    if (dir >= 0 && dir < 4) {
      qv.answered = true; qv.chosenSlot = dir; qv.answeredAt = now;
      if (dir == qv.correctSlot) {
        qv.wasCorrect = true;
        score.send(static_cast<uint16_t>(elapsed), now);
        multi.sendDuelScore(ms.round, score.localAnswer);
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
    if (input.justPressed(BTN_A)) {
      cardFlipped = true;
      sfx.playSelect();
      if (g35.questId[2] == wp_growth::CARD && g35.questProg[2] < wp_growth::QUEST_TARGET[wp_growth::CARD]) {
        const uint16_t card = vocab.activePackId * WP_MAX_WORDS + item->wordIdx;
        const uint8_t seen = g35.questProg[2];
        bool alreadySeen = false;
        for (uint8_t i = 0; i < seen; ++i) alreadySeen |= g35.questCards[i] == card;
        if (!alreadySeen) {
          g35.questCards[seen] = card;
          trackQuest(wp_growth::CARD);
        }
      }
    }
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
  if (!summaryStamped) {
    if (now - summaryStartMs >= FlowTiming::STAMP_MS) {
      summaryStamped = true;
      sfx.playStamp(roundGrade);
    }
    return;
  }
  if (!SummaryActionState{}.inputReady(now, summaryStartMs)) return;
  const bool back = input.justPressed(BTN_B);
  if (!back && !input.justPressed(BTN_A)) return;
  sfx.playSelect();
  if (!back && currentSummaryActions().continueKind() != CONT_NONE) {
    const uint8_t next = summaryWasDaily ? POST_BOX_DAILY : POST_BOX_FREE;
    if (r37.boxesPending) {
      postBoxContinue = next;
      startBox(now);
    } else {
      startSummaryContinuation(next, now);
    }
    return;
  }
  setPetAnim(ANIM_HAPPY, 2500);
  setSpeech("远征辛苦啦喵!", 3000);
  returnHomeFromExpedition(now);
}

void handleEvolve(uint32_t now) {
  if ((now - evolveStartMs > 1200) && (input.justPressed(BTN_A) || input.justPressed(BTN_B))) {
    sfx.playSelect();
    if (evolveReturnScreen == SCR_QUIZ) prepareCurrentQuestion(now);
    else if (evolveReturnScreen == SCR_SUMMARY) enterSummary(now);
    else curScreen = evolveReturnScreen;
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
  Serial.println("\n[WordPet v4.0] Booting Xueersi XiaoMiao ESP32...");

  lastActiveMs = millis();
  input.begin(lastActiveMs);
  initSensors();
  sfx.begin();
  disp.begin();

  // Mount LittleFS and load whichever vocab pack (0..3) was persisted in NVS BEFORE loading word states!
  const bool mounted = storage.begin();
  const bool resetUnfinished = mounted && LittleFS.exists(RESET_MARKER) && !completeSaveReset();
  if (resetUnfinished) vocab.useBuiltIn();
  const uint8_t savedPack = storage.savedActivePack(false);
  bool cacheReleased = false;
  const auto loadBootPack = [&](uint8_t pack) {
    if (pack == 0) vocab.useBuiltIn();
    else if (!vocab.loadFromLittleFS(pack)) return LOAD_CORRUPT;
    LoadStatus status = storage.load(engine, vocab.wordCount, vocab.packCrc, millis(), pack);
    if (status == LOAD_OOM) {
      cacheReleased |= vocab.releaseRamCacheForRadio();
      status = storage.load(engine, vocab.wordCount, vocab.packCrc, millis(), pack);
    }
    return status;
  };
  LoadStatus loadStatus = resetUnfinished ? LOAD_CORRUPT : loadBootPack(savedPack);
  if (loadStatus == LOAD_CORRUPT && !resetUnfinished) {
    const uint8_t previousPack = storage.savedActivePack(true);
    if (previousPack <= MAX_CUSTOM_PACKS && previousPack != savedPack) loadStatus = loadBootPack(previousPack);
  }
  if (loadStatus == LOAD_OOM || loadStatus == LOAD_CORRUPT) {
    storageReadOnly = true;
    Serial.println("[WordPet] WARN: save load failed, storage is read-only");
    engine.reset(vocab.wordCount);
    engine.cfg.activePack = vocab.activePackId;
  }
  sfx.enabled = (engine.cfg.sound != 0);
  deviceMacValid = esp_read_mac(deviceMac, ESP_MAC_WIFI_STA) == ESP_OK;
  if (!wp_commercial::loadConfig(c40)) {
    c40 = wp_commercial::initialConfig(storage.loadedExisting(), engine.stat.answered);
    c40Dirty = !storageReadOnly;
    c40SeedRequired = loadStatus == LOAD_FRESH;
  } else if (!(c40.flags & wp_commercial::FTUE_DONE) && engine.stat.answered > 0) {
    c40.flags |= wp_commercial::FTUE_DONE;
    c40Dirty = !storageReadOnly;
  }
  gp3.load();
  gp3.loadV35();
  wp_growth::loadGrowth(g35);
  wp_rewards::loadRewards(r37);
  if (wp_growth::recoverVaultMigration(engine, g35)) {
    g35Dirty = true;
    storage.markDirty();
    flushAllSaves(millis(), true);
  }
  loadShelfEvolution(storage.loadedExisting());
  prepareGrowthDay();
  prepareRewardDay();
  if (g35.flags & wp_growth::PENDING_VAULT_MIGRATION) flushAllSaves(millis(), true);
  dayLog.loadFromFile();

  bool advancedDay = engine.onColdBoot();
  if (advancedDay) {
    finishStudyDayAdvance(true);
    gp3.shouldEnterBox(engine, 0);
    flushAllSaves(millis(), true);
    if (!beforeDeadline(millis(), speechUntil)) setSpeech("小喵想你了", 4000);
  } else {
    gp3.shouldEnterBox(engine, 0);
    flushDirtySaves(millis());
  }
  updateRewardUnlocks();
  flushDirtySaves(millis());
  if (cacheReleased) vocab.reloadRamCacheAfterRadio();
  initCompanionHooks();

  disp.clear(Col::PANEL_BG);
  disp.roundRect(4, 4, SCREEN_W - 8, SCREEN_H - 8, Col::BORDER);
  drawOwnPet(80, 62, engine.pet.stage, ANIM_HAPPY, millis());
  disp.drawTextCentered(74, "WordPet 词宠 v4.0", Col::YELLOW);
  char subtitle[48];
  snprintf(subtitle, sizeof(subtitle), "%s / %s", petName(), vocab.packName);
  disp.drawTextWrapped2Lines(6, 93, 148, 26, subtitle, Col::CYAN);
  disp.show();
  if (sfx.enabled && !storageReadOnly) sfx.playBoot();

  uint32_t t0 = millis();
  while (millis() - t0 < 950) { sfx.update(); delay(10); }
  lastUptimeTickMs = millis();
  lastActiveMs = lastUptimeTickMs;
  if (!storageReadOnly && !(c40.flags & wp_commercial::FTUE_DONE)) {
    onboardPace = paceIndex(engine.cfg.newPerDay);
    onboardName = c40.petNameId;
    curScreen = SCR_ONBOARD;
  }

  Serial.printf("[WordPet v4.0] Ready! Rst:%d Heap:%u StackFree:%u Day:%u Stage:%u Branch:%u Fish:%u Pack:%s(%u) Font:%u\n",
                static_cast<int>(esp_reset_reason()),
                static_cast<unsigned>(ESP.getFreeHeap()),
                static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                engine.day.studyDay, engine.pet.stage, engine.pet.branch, engine.pet.fish,
                vocab.packName, vocab.wordCount, CN_FONT_COUNT);
  while (Serial.available()) Serial.read(); // flush any USB reset glitch bytes
}

void handleFrame(uint32_t now) {
  const ScreenId previous = curScreen;
  switch (curScreen) {
    case SCR_HOME:       handleHome(now);      break;
    case SCR_CHARM:      handleCharm(now);     break;
    case SCR_NEW_INTRO:  handleNewIntro(now);  break;
    case SCR_QUIZ:       handleQuiz(now);      break;
    case SCR_SUMMARY:    handleSummary(now);   break;
    case SCR_CARD:       handleCard(now);      break;
    case SCR_SHOP:       handleShop(now);      break;
    case SCR_STATS:      handleStats(now);     break;
    case SCR_EVOLVE:     handleEvolve(now);    break;
    case SCR_RESCUE:     handleRescue(now);    break;
    case SCR_BOSS:       handleBoss(now);      break;
    case SCR_TRUEFALSE:  handleTrueFalse(now); break;
    case SCR_SYLLABLE:   handleSyllable(now);  break;
    case SCR_WIFI:       handleWifi(now);      break;
    case SCR_MULTI:      handleMulti(now);     break;
    case SCR_SENSOR_CAL: handleSensorCal(now); break;
    case SCR_ONBOARD:    handleOnboard(now);   break;
    case SCR_PRACTICE:   handlePractice(now);  break;
    case SCR_ABOUT:      handleAbout(now);     break;
    case SCR_FACTORY_QA: handleFactoryQa(now); break;
    case SCR_RESET_CONFIRM: handleResetConfirm(now); break;
    default: break;
  }
  if (curScreen != previous && (previous == SCR_STATS || previous == SCR_TRUEFALSE ||
                                previous == SCR_SYLLABLE)) flushDirtySaves(now);
}

void renderFrame(uint32_t now) {
  switch (curScreen) {
    case SCR_HOME:       renderHome(now);      break;
    case SCR_CHARM:      renderCharm();        break;
    case SCR_NEW_INTRO:  renderNewIntro(now);  break;
    case SCR_QUIZ:       renderQuiz(now);      break;
    case SCR_SUMMARY:    renderSummary(now);   break;
    case SCR_CARD:       renderCard(now);      break;
    case SCR_SHOP:       renderShop(now);      break;
    case SCR_STATS:      renderStats(now);     break;
    case SCR_EVOLVE:     renderEvolve(now);    break;
    case SCR_RESCUE:     renderRescue(now);    break;
    case SCR_BOSS:       renderBoss(now);      break;
    case SCR_TRUEFALSE:  renderTrueFalse(now); break;
    case SCR_SYLLABLE:   renderSyllable(now);  break;
    case SCR_WIFI:       renderWifi(now);      break;
    case SCR_MULTI:      renderMulti(now);     break;
    case SCR_SENSOR_CAL: renderSensorCal();   break;
    case SCR_ONBOARD:    renderOnboard(now);   break;
    case SCR_PRACTICE:   renderPractice(now);  break;
    case SCR_ABOUT:      renderAbout();        break;
    case SCR_FACTORY_QA: renderFactoryQa();    break;
    case SCR_RESET_CONFIRM: renderResetConfirm(now); break;
    default: break;
  }

  disp.setOffset(0, 0);
  if (boxPlaying) {
    drawBox(now);
  } else if (curScreen < SCR_ONBOARD && !(curScreen == SCR_HOME && storageReadOnly) &&
             beforeDeadline(now, questToastUntil)) {
    const int toastY = curScreen == SCR_HOME ? 18 : 1;
    disp.fillRoundRect(8, toastY, 144, 15, Col::PANEL_CARD);
    char toast[36];
    const char* title = perfectToast ? "完美日!宝箱开启" : "任务完成!";
    if (questToastFish) snprintf(toast, sizeof(toast), "%s +%u鱼", title, questToastFish);
    else snprintf(toast, sizeof(toast), "%s", title);
    disp.drawTextCentered(toastY + 1, toast, Col::GOLD);
    if (curScreen != SCR_HOME && curScreen != SCR_SHOP) drawParticles();
  }
  disp.show(now);
}

void cleanupExitedScreen(ScreenId previous) {
  if (curScreen == previous) return;
  if (previous == SCR_FACTORY_QA) {
    sfx.stop();
    qaBuzzerRunning = false;
    return;
  }
  if (previous == SCR_WIFI) wifiPortal.stop();
  else if (previous == SCR_MULTI) multi.stop();
  else return;
  vocab.reloadRamCacheAfterRadio();
}

void loop() {
  static uint32_t lastFrameMs = 0;
  uint32_t now = millis();
  const uint32_t previousInputMs = input.lastAnyInputMs;
  input.update(now);
  if (input.lastAnyInputMs != previousInputMs) lastActiveMs = now;
  sfx.update();
  const ScreenId beforeSerial = curScreen;
  companion.pollSerial(Serial);
  cleanupExitedScreen(beforeSerial);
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
    if (input.justPressed(BTN_B)) {
      exitScreensaver();
      disp.setOffset(0, 0);
      renderFrame(now);
      lastFrameMs = now;
    } else {
      if (deskPackId != vocab.activePackId || deskPackCrc != vocab.packCrc) resetDeskCards(now);
      const bool previous = input.justPressed(BTN_LEFT) || input.justPressed(BTN_UP);
      const bool next = input.justPressed(BTN_RIGHT) || input.justPressed(BTN_DOWN);
      if (previous || next) {
        deskSaver.step(engine.words, vocab.wordCount, !previous, now);
        loadDeskWord();
      } else if (input.justPressed(BTN_A)) {
        deskSaver.flip(now);
      } else if (deskSaver.tick(engine.words, vocab.wordCount, now)) {
        loadDeskWord();
      }
      if (juice.screensaverFrameDue(now)) renderDeskScreen(now);
    }
    input.consumeFrame();
    delay(4);
    return;
  }

  updateSensors(now, curScreen == SCR_HOME || curScreen == SCR_BOSS || curScreen == SCR_SENSOR_CAL ||
                     summaryHighFiveActive() || curScreen == SCR_FACTORY_QA,
                curScreen == SCR_SENSOR_CAL);
  const uint32_t elapsed = now - lastFrameMs;
  if (elapsed >= 33 || (elapsed >= 12 && input.hasLatchedInput())) {
    lastFrameMs = now;
    if (!beforeDeadline(now, speechUntil)) speechUntil = 0;
    if (!beforeDeadline(now, petAnimUntil)) petAnimUntil = 0;
    if (!beforeDeadline(now, qv.feverUntil)) qv.feverUntil = 0;
    if (!beforeDeadline(now, questToastUntil)) questToastUntil = 0;
    updateParticles(now);
    juice.update(now, disp);

    const ScreenId previous = curScreen;
    const bool wasBoxPlaying = boxPlaying;
    if (curScreen == SCR_HOME) startBox(now);
    if (boxPlaying) advanceBox(now);
    else handleFrame(now);
    cleanupExitedScreen(previous);
    if (curScreen != SCR_SUMMARY) postBoxContinue = POST_BOX_NONE;
    if (curScreen == SCR_HOME) {
      if (dailySummaryDay) returnHomeFromExpedition(now);
      startBox(now);
      if (previous != SCR_HOME || (wasBoxPlaying && !boxPlaying)) {
        lightTouch.reset();
      }
    }
    updateRewardUnlocks();
    if (curScreen != SCR_SCREENSAVER) renderFrame(now);
    input.consumeFrame();
  }
  delay(4);
}
