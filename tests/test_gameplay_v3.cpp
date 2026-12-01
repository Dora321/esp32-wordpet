#include "gameplay_v3.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#include <string>

static std::mt19937 randomGenerator(0x574F5244);
static uint32_t randomWord() { return randomGenerator(); }
static uint32_t zero() { return 0; }
static uint32_t four() { return 4; }
static uint32_t thirtyFour() { return 34; }
static uint32_t thirtyFive() { return 35; }

static void testBranches() {
  WordPetEngine engine;
  GameplayV3 gameplay;
  engine.stat.answered = engine.stat.correct = 15;
  gameplay.recordAnswerTime(2000);
  gameplay.recordAnswerTime(2400);
  assert(gameplay.save.timedAnswers == 2 && gameplay.save.totalAnswerMs == 4400);
  assert(gameplay.evaluateBranch(engine) == BRANCH_NONE);
  engine.pet.stage = 2;
  engine.day.totalDays = 5;
  assert(gameplay.evaluateBranch(engine) == BRANCH_FLASH);
  gameplay.save.totalAnswerMs = 4402;
  assert(gameplay.evaluateBranch(engine) == BRANCH_FLASH);
  engine.pet.branch = BRANCH_NONE;
  assert(gameplay.evaluateBranch(engine) == BRANCH_SCHOLAR);
  engine.pet.branch = BRANCH_NONE;
  engine.stat.answered = 25;
  engine.stat.correct = 22;
  gameplay.save = {};
  assert(gameplay.evaluateBranch(engine) == BRANCH_SCHOLAR);  // exactly 88%
  engine.pet.branch = BRANCH_NONE;
  engine.stat.correct = 21;
  assert(gameplay.evaluateBranch(engine) == BRANCH_GUARDIAN);
  engine.pet.branch = BRANCH_NONE;
  engine.day.totalDays = 4;
  engine.stat.answered = 12;
  engine.stat.correct = 9;
  gameplay.recordAnswerTime(1);
  assert(gameplay.evaluateBranch(engine) == BRANCH_SCHOLAR);  // 75% fallback, too few for Flash
  engine.pet.branch = BRANCH_NONE;
  engine.stat.correct = 8;
  assert(gameplay.evaluateBranch(engine) == BRANCH_GUARDIAN);
  engine.pet.branch = BRANCH_NONE;
  engine.stat.answered = engine.stat.correct = UINT32_MAX;
  gameplay.save.totalAnswerMs = UINT32_MAX;
  gameplay.recordAnswerTime(2);
  assert(gameplay.save.timedAnswers == 1 && gameplay.save.totalAnswerMs == UINT32_MAX);
  assert(gameplay.evaluateBranch(engine) == BRANCH_SCHOLAR);  // accuracy multiplication stays in range
  assert(std::strcmp(getBranchName(BRANCH_NONE, 1), "幼年小喵") == 0);
  assert(std::strcmp(getBranchName(BRANCH_FLASH, 2), "闪电喵") == 0);
  assert(std::strcmp(getBranchName(BRANCH_GUARDIAN, 3), "坚持喵") == 0);
  assert(getBranchPerks(BRANCH_SCHOLAR).promotionBonusExp == 2);
  assert(getBranchPerks(BRANCH_FLASH).feverDurationMs == 12000);
  assert(getBranchPerks(BRANCH_GUARDIAN).dailyHungerDecay == 20);
  assert(getBranchPerks(BRANCH_NONE).feverDurationMs == 10000);
  assert(getBranchPerks(BRANCH_NONE).dailyHungerDecay == 30);
}

static void testRescue() {
  WordPetEngine engine;
  GameplayV3 gameplay;
  RescueState rescue;
  engine.reset(61);
  engine.cfg.newPerDay = 5;
  engine.day.studyDay = 12;
  engine.pet.flags = 0x08;
  for (uint16_t i = 0; i < 40; ++i) engine.words[i] = {10, 2, 0, 0};
  engine.words[14] = {12, 1, 10, 0};
  assert(!gameplay.shouldEnterBox(engine, 0));
  assert(engine.pet.flags == 0x08 && !rescue.start(engine));
  engine.words[14].dueDay = 8;
  engine.words[5].dueDay = 5;
  engine.words[9].dueDay = 5;
  engine.words[9].lapses = 3;
  const WordPetEngine& view = engine;
  assert(gameplay.shouldEnterBox(view, 0) && engine.pet.flags == 0x08);
  engine.cfg.newPerDay = 10;
  for (uint16_t i = 40; i < 59; ++i) engine.words[i] = {10, 2, 0, 0};
  assert(!gameplay.shouldEnterBox(view, 0));
  engine.words[59] = {10, 2, 0, 0};
  assert(gameplay.shouldEnterBox(engine, 0) && engine.pet.flags == 0x09);
  uint16_t ranked[3];
  assert(buildRescueBattle(engine, ranked) == 3);
  assert(ranked[0] == 9 && ranked[1] == 5 && ranked[2] == 14);
  assert(rescue.start(engine) && rescue.count == 3);
  assert(!rescue.submitAnswer(engine, false) && rescue.showHint && rescue.step == 0);
  assert(!rescue.submitAnswer(engine, false) && rescue.showHint && rescue.step == 0);
  assert(!rescue.submitAnswer(engine, true) && !rescue.showHint && rescue.step == 1);
  assert(!rescue.submitAnswer(engine, true) && rescue.step == 2);
  engine.pet.mood = 70;
  const char* message = rescue.submitAnswer(engine, true);
  assert(message && std::strcmp(message, "小喵跳出纸箱啦!") == 0);
  assert(engine.pet.flags == 0x08 && engine.pet.mood == 90 && engine.pet.fish == 8);
  assert(!rescue.submitAnswer(engine, true) && engine.pet.fish == 8);

  engine.reset(10);
  engine.words[2] = {3, 1, 0, 0};
  engine.words[3] = {6, 4, 0, 0};
  engine.words[4] = {6, 4, 2, 0};
  assert(!gameplay.shouldEnterBox(engine, 900000));
  gameplay.recordSeen(900000);
  gameplay.recordSeen(0);
  gameplay.recordSeen(899999);
  assert(!gameplay.shouldEnterBox(engine, 0));
  assert(!gameplay.shouldEnterBox(engine, 899999));
  assert(!gameplay.shouldEnterBox(engine, 900000 + 3 * 86400 - 1));
  assert(gameplay.shouldEnterBox(engine, 900000 + 3 * 86400));
  assert(rescue.start(engine) && rescue.count == 3);
  assert(rescue.words[0] == 4 && rescue.words[1] == 2 && rescue.words[2] == 3);

  engine.reset(1);
  assert(gameplay.shouldEnterBox(engine, 900000 + 3 * 86400));
  assert(rescue.start(engine) && rescue.count == 1 && rescue.words[0] == 0);
  engine.pet.fish = UINT16_MAX;
  assert(rescue.submitAnswer(engine, true) && engine.pet.mood == 100 && engine.pet.fish == UINT16_MAX);
}

static void testCalibratedDodge() {
  for (bool reverse : {false, true}) {
    GameplayV3 gameplay;
    WordPetEngine engine;
    engine.reset(8);
    BossBattle boss;
    assert(gameplay.normalizedLightDarkness(1000) == -1);
    gameplay.v35.lightCalibrated = 1;
    gameplay.v35.lightBrightAdc = reverse ? 400 : 2000;
    gameplay.v35.lightDarkAdc = reverse ? 2000 : 400;
    assert(gameplay.normalizedLightDarkness(reverse ? 300 : 2100) == 0);
    assert(gameplay.normalizedLightDarkness(reverse ? 2100 : 300) == 1000);
    assert(gameplay.normalizedLightDarkness(1200) == 500);

    engine.day.studyDay = 7;
    assert(gameplay.startBoss(engine, boss, 0));
    assert(!gameplay.triggerManualDodge(engine, boss, 0));
    assert(!gameplay.updateLightDodge(engine, boss, 1200, 0));
    assert(!gameplay.updateLightDodge(engine, boss, reverse ? 1439 : 961, BossBattle::WAIT_MS));
    assert(gameplay.updateLightDodge(engine, boss, reverse ? 1440 : 960, BossBattle::WAIT_MS + 50));
    assert(boss.dodgeSuccess && boss.playerShield == 3 && engine.pet.fish == 6);
    assert(!gameplay.triggerManualDodge(engine, boss, BossBattle::WAIT_MS + 100));
    assert(gameplay.triggerManualDodge(engine, boss, BossBattle::WAIT_MS * 2 + 50));
    assert(boss.dodgeSuccess && boss.playerShield == 3 && engine.pet.fish == 7);
    gameplay.v35.lightDarkAdc = gameplay.v35.lightBrightAdc + 39;
    assert(gameplay.normalizedLightDarkness(1200) == -1);
  }
}

static void testV35RewardsAndCalendar() {
  GameplayV3 gameplay;
  WordPetEngine engine;
  assert(!gameplay.buyStreakShield(engine));
  engine.pet.fish = 100;
  assert(gameplay.buyStreakShield(engine) && gameplay.buyStreakShield(engine));
  assert(!gameplay.buyStreakShield(engine) && engine.pet.fish == 50);
  assert(gameplay.recordDailyCompletion(4, 20000) && gameplay.v35.streakDays == 1);
  assert(!gameplay.recordDailyCompletion(4, 20000));
  assert(gameplay.recordDailyCompletion(5, 20001) && gameplay.v35.streakDays == 2);
  assert(gameplay.recordDailyCompletion(6, 20004) && gameplay.v35.streakDays == 5);
  assert(gameplay.v35.streakShields == 0 && gameplay.v35.bestStreak == 5);
  assert(gameplay.recordDailyCompletion(8, 20006) && gameplay.v35.streakDays == 1);
  assert(gameplay.v35.bestStreak == 5);

  assert(gameplay.grantMiniFish(engine, 7) == 7);
  assert(gameplay.grantMiniFish(engine, 8) == 3);
  assert(gameplay.grantMiniFish(engine, 1) == 0 && engine.pet.fish == 60);
  gameplay.v35.dailyMiniFish = 0;
  engine.pet.fish = UINT16_MAX - 2;
  assert(gameplay.grantMiniFish(engine, 7) == 2 && gameplay.miniFishRemaining() == 8);

  constexpr uint32_t boundary = 20000 * 86400u - 4 * 3600;
  assert(!gameplay.advanceCalendarDay(engine, boundary - 1));
  assert(gameplay.v35.lastAdvanceCalDay == 19999);
  engine.day.dayFlags |= 1;
  assert(engine.onColdBoot() && engine.day.studyDay == 2);
  gameplay.v35.offlineDayAdvanced = 1;
  assert(!gameplay.advanceCalendarDay(engine, boundary));
  assert(engine.day.studyDay == 2 && gameplay.v35.lastAdvanceCalDay == 20000);
  assert(!gameplay.v35.offlineDayAdvanced);
  assert(gameplay.advanceCalendarDay(engine, boundary + 86400) && engine.day.studyDay == 3);

  gameplay.markMonsterTamed(0);
  engine.reset(3);
  engine.words[1].hist = 1;
  engine.words[2].box = 1;
  assert(!gameplay.isWordTamed(engine.words[0]) && gameplay.countTamedWords(engine) == 2);
  engine.reset(3);
  assert(gameplay.countTamedWords(engine) == 0);
}

static void testBoss() {
  WordPetEngine engine;
  GameplayV3 gameplay;
  BossBattle battle;
  engine.reset(10);
  for (uint8_t i = 0; i < 8; ++i) engine.words[i] = {7, 2, i, 0};
  engine.day.studyDay = 6;
  assert(!gameplay.isBossReady(engine) && !gameplay.startBoss(engine, battle, 0));
  engine.day.studyDay = 7;
  assert(gameplay.isBossReady(engine) && gameplay.startBoss(engine, battle, 0));
  assert(battle.weekly() && battle.active() && battle.bossHp == 5 && battle.playerShield == 3);
  assert(battle.currentWord() == 7);
  for (uint8_t i = 0; i < 5; ++i) assert(battle.words[i] == 7 - i);
  assert(!gameplay.startBoss(engine, battle, 0));
  assert(!gameplay.updateLightDodge(engine, battle, 1000, 0));
  battle.update(6999);
  assert(battle.phase == BOSS_WAITING);
  battle.update(7000);
  assert(battle.phase == BOSS_CHARGING && battle.chargeElapsedMs(7250) == 250);
  assert(!gameplay.updateLightDodge(engine, battle, 650, 7250));
  assert(gameplay.updateLightDodge(engine, battle, 649, 7290));
  assert(battle.dodgeSuccess && battle.phase == BOSS_WAITING && battle.playerShield == 3);
  assert(engine.pet.fish == 6);
  assert(!gameplay.updateLightDodge(engine, battle, 649, 7300) && engine.pet.fish == 6);
  battle.update(14290);
  assert(battle.phase == BOSS_CHARGING && !battle.dodgeSuccess);
  assert(gameplay.submitBossAnswer(engine, battle, false, 14500) == BOSS_CHARGING);
  assert(battle.bossHp == 5 && battle.currentWord() == 7);
  assert(gameplay.submitBossAnswer(engine, battle, true, 16789) == BOSS_WAITING);
  assert(battle.bossHp == 4 && battle.playerShield == 3);
  for (uint32_t now = 16790; now < 16794; ++now) {
    gameplay.submitBossAnswer(engine, battle, true, now);
  }
  assert(battle.phase == BOSS_WON && battle.bossHp == 0 && battle.chestDropped);
  assert(gameplay.save.bossWins == 1 && gameplay.save.lastBossDay == 7 && engine.pet.fish == 14);
  assert(!gameplay.isBossReady(engine) && gameplay.submitBossAnswer(engine, battle, true, 17000) == BOSS_WON);
  assert(gameplay.claimBossChest(engine, battle, zero) == (GameplayV3::CHEST_DECO_FLAG | DECO_BOOKSHELF));
  assert(gameplay.save.chestsOpened == 1 && !battle.chestDropped);
  assert(gameplay.claimBossChest(engine, battle, zero) == 0 && engine.pet.fish == 14);

  assert(gameplay.startBoss(engine, battle, 0, randomWord, true) && !battle.weekly());
  for (uint8_t i = 0; i < 5; ++i) gameplay.submitBossAnswer(engine, battle, true, i);
  assert(battle.phase == BOSS_WON && !battle.chestDropped && gameplay.save.bossWins == 1);
  assert(engine.pet.fish == 14);

  engine.day.studyDay = 14;
  assert(gameplay.isBossReady(engine) && gameplay.startBoss(engine, battle, UINT32_MAX - 4000));
  assert(!gameplay.updateLightDodge(engine, battle, 600, UINT32_MAX - 4000));
  assert(gameplay.updateLightDodge(engine, battle, 349, 3000));  // millis() wrapped during the wait
  assert(engine.pet.fish == 15);
  gameplay.exitBoss(engine, battle);
  assert(battle.phase == BOSS_IDLE && gameplay.isBossReady(engine));

  assert(gameplay.startBoss(engine, battle, 0));
  assert(!gameplay.updateLightDodge(engine, battle, 551, 0));
  assert(gameplay.updateLightDodge(engine, battle, 349, 7000));  // also below the absolute threshold
  assert(engine.pet.fish == 16);
  gameplay.exitBoss(engine, battle);

  assert(gameplay.startBoss(engine, battle, 0));
  assert(!gameplay.updateLightDodge(engine, battle, 100, 0));
  assert(!gameplay.updateLightDodge(engine, battle, 100, 7000));
  assert(gameplay.submitBossAnswer(engine, battle, true, 9500) == BOSS_WAITING);
  assert(battle.playerShield == 2 && battle.bossHp == 4);  // attack lands at the exact deadline
  battle.update(19000);
  assert(battle.playerShield == 1);
  battle.update(28500);
  assert(battle.phase == BOSS_LOST && battle.playerShield == 0 && gameplay.isBossReady(engine));
  assert(gameplay.submitBossAnswer(engine, battle, true, 28501) == BOSS_LOST);

  engine.reset(20);
  engine.words[3] = {7, 1, 2, 0};
  for (uint16_t i : {7, 8, 9, 10, 11, 12}) engine.words[i] = {7, 2, 0, 0};
  assert(gameplay.startBoss(engine, battle, 0, randomWord, true));
  assert(battle.words[0] == 3);
  for (uint8_t i = 1; i < 5; ++i) {
    assert(battle.words[i] >= 7 && battle.words[i] <= 12);
    for (uint8_t j = 1; j < i; ++j) assert(battle.words[j] != battle.words[i]);
  }
  gameplay.exitBoss(engine, battle);
  engine.reset(1);
  assert(gameplay.startBoss(engine, battle, 0, nullptr, true));
  for (auto word : battle.words) assert(word == 0);
}

static void testQuestions() {
  unsigned truths = 0;
  for (unsigned i = 0; i < 2000; ++i) {
    const auto puzzle = buildTrueFalse(12, 34, randomWord);
    assert(puzzle.wordIdx == 12 && puzzle.meaningIdx == (puzzle.isTrue ? 12 : 34));
    assert(puzzle.correctTap(SLOT_RIGHT) == puzzle.isTrue);
    assert(puzzle.correctTap(SLOT_LEFT) != puzzle.isTrue && !puzzle.correctTap(SLOT_UP));
    truths += puzzle.isTrue;
  }
  assert(truths > 900 && truths < 1100);
  assert(buildTrueFalse(4, 4, randomWord).isTrue);

  constexpr const char* words[] = {
    "abandon", "accomplish", "comprehend", "another", "banana", "beautiful", "because",
    "character", "congratulations", "development", "exercise", "extraordinary", "friendship",
    "important", "laughter", "rhythm", "school", "through", "understand", "WONDERFUL"
  };
  SyllablePuzzle puzzle;
  assert(!buildSyllablePuzzle(nullptr, randomWord, puzzle));
  assert(!buildSyllablePuzzle("small", randomWord, puzzle));
  assert(!puzzle.tap(SLOT_LEFT));
  constexpr uint8_t slots[] = {SLOT_LEFT, SLOT_UP, SLOT_RIGHT};
  for (const char* word : words) {
    assert(buildSyllablePuzzle(word, randomWord, puzzle));
    std::string reassembled;
    for (auto chunk : puzzle.chunks) {
      assert(chunk.size() >= 2);
      reassembled.append(chunk);
    }
    assert(reassembled == word);
    assert(puzzle.slotToChunk[SLOT_LEFT] != 0 || puzzle.slotToChunk[SLOT_UP] != 1 ||
           puzzle.slotToChunk[SLOT_RIGHT] != 2);
    assert(!puzzle.undo() && !puzzle.tap(SLOT_DOWN) && !puzzle.tap(255));
    uint8_t orderedSlots[3]{};
    for (uint8_t slot : slots) orderedSlots[puzzle.slotToChunk[slot]] = slot;
    assert(!puzzle.tap(orderedSlots[1]));
    assert(puzzle.tap(orderedSlots[0]) && puzzle.step == 1);
    assert(!puzzle.tap(orderedSlots[0]) && puzzle.undo() && puzzle.step == 0);
    for (auto slot : orderedSlots) assert(puzzle.tap(slot));
    assert(puzzle.complete() && !puzzle.tap(orderedSlots[0]));
    assert(puzzle.undo() && puzzle.tap(orderedSlots[2]) && puzzle.complete());
    puzzle.reset();
    assert(puzzle.step == 0 && !puzzle.complete());
  }
  assert(buildSyllablePuzzle("abandon", nullptr, puzzle));
  assert(puzzle.chunks[0] == "ab" && puzzle.chunks[1] == "an" && puzzle.chunks[2] == "don");
  assert(buildSyllablePuzzle("accomplish", nullptr, puzzle));
  assert(puzzle.chunks[0] == "ac" && puzzle.chunks[1] == "com" && puzzle.chunks[2] == "plish");
  assert(buildSyllablePuzzle("comprehend", nullptr, puzzle));
  assert(puzzle.chunks[0] == "com" && puzzle.chunks[1] == "pre" && puzzle.chunks[2] == "hend");
  assert(buildSyllablePuzzle("aaaaaa", nullptr, puzzle));
  assert(puzzle.tap(SLOT_RIGHT) && !puzzle.tap(SLOT_RIGHT));
  assert(puzzle.tap(SLOT_UP) && puzzle.tap(SLOT_LEFT) && puzzle.complete());
}

static void testShopChestAndCodex() {
  WordPetEngine engine;
  GameplayV3 gameplay;
  bool bought = true;
  assert(!gameplay.buyOrToggleDeco(engine, 4, bought) && !bought);
  constexpr uint8_t prices[] = {12, 18, 15, 24};
  for (uint8_t i = 0; i < 4; ++i) {
    const uint8_t bit = 1u << i;
    engine.pet.fish = prices[i] - 1;
    assert(!gameplay.buyOrToggleDeco(engine, i, bought) && !(gameplay.save.decoOwned & bit));
    engine.pet.fish = prices[i];
    assert(gameplay.buyOrToggleDeco(engine, i, bought) && bought && engine.pet.fish == 0);
    assert((gameplay.save.decoOwned & bit) && (gameplay.save.decoEquipped & bit));
    assert(gameplay.buyOrToggleDeco(engine, i, bought) && !bought && !(gameplay.save.decoEquipped & bit));
    assert(gameplay.buyOrToggleDeco(engine, i, bought) && !bought && (gameplay.save.decoEquipped & bit));
  }
  assert(gameplay.openGoldenChest(engine, zero) == 4);  // all owned
  gameplay.save.decoOwned &= ~DECO_FISHTANK;
  gameplay.save.decoEquipped &= ~DECO_FISHTANK;
  assert(gameplay.openGoldenChest(engine, nullptr) == 4 && engine.pet.fish == 8);
  assert(gameplay.openGoldenChest(engine, thirtyFive) == 4 && engine.pet.fish == 12);
  assert(gameplay.openGoldenChest(engine, thirtyFour) == (GameplayV3::CHEST_DECO_FLAG | DECO_FISHTANK));
  assert(gameplay.save.decoOwned & DECO_FISHTANK);
  assert(!(gameplay.save.decoEquipped & DECO_FISHTANK));
  assert(gameplay.openGoldenChest(engine, four) == 8 && engine.pet.fish == 20);
  assert(gameplay.save.chestsOpened == 5);

  for (uint16_t index : {0, 7, 8, 1023}) {
    assert(!gameplay.isMonsterTamed(index));
    assert(gameplay.markMonsterTamed(index) && gameplay.isMonsterTamed(index));
    assert(!gameplay.markMonsterTamed(index));
  }
  assert(!gameplay.markMonsterTamed(1024) && !gameplay.isMonsterTamed(UINT16_MAX));
  assert(gameplay.countTamedMonsters(0) == 0 && gameplay.countTamedMonsters(8) == 2);
  assert(gameplay.countTamedMonsters(1023) == 3 && gameplay.countTamedMonsters(UINT16_MAX) == 4);
}

static void testDayLog() {
  DayLogRing days;
  std::array<uint8_t, DayLogRing::FILE_BYTES> bytes{};
  std::size_t used = 0;
  DayLogEntry entry{};
  assert(!days.get(0, entry) && days.loadBuffer(nullptr, 0));
  const DayLogEntry first{0x1234, 0x56789ABC, 13, 8, 5, 2};
  assert(DayLogRing::appendToBuffer(bytes.data(), bytes.size(), used, first));
  constexpr uint8_t encoded[] = {0x34, 0x12, 0xbc, 0x9a, 0x78, 0x56, 13, 8, 5, 2};
  assert(std::memcmp(bytes.data(), encoded, sizeof(encoded)) == 0);
  assert(!DayLogRing::appendToBuffer(bytes.data(), used, used, first) && used == 10);
  assert(!DayLogRing::readBufferEntry(bytes.data(), used, 1, entry));
  used = 0;
  for (uint16_t day = 1; day <= 400; ++day) {
    const DayLogEntry next{day, uint32_t{day} * 86400u, 9, 8, 3, 4};
    days.append(next);
    assert(DayLogRing::appendToBuffer(bytes.data(), bytes.size(), used, next));
  }
  assert(used == 3650 && days.size() == 30);
  assert(DayLogRing::readBufferEntry(bytes.data(), used, 0, entry) && entry.studyDay == 36);
  assert(DayLogRing::readBufferEntry(bytes.data(), used, 364, entry) && entry.studyDay == 400);
  assert(entry.epoch == 400 * 86400u && entry.answered == 9 && entry.correct == 8);
  assert(entry.newLearned == 3 && entry.promoted == 4);
  assert(days.get(0, entry) && entry.studyDay == 371);
  assert(days.get(29, entry) && entry.studyDay == 400);
  DayLogRing restored;
  assert(restored.loadBuffer(bytes.data(), used) && restored.size() == 30);
  assert(!restored.loadBuffer(bytes.data(), used - 1) && restored.size() == 30);
  for (std::size_t i = 0; i < restored.size(); ++i) {
    assert(restored.get(i, entry) && entry.studyDay == 371 + i);
  }
  assert(restored.loadBuffer(nullptr, 0) && restored.size() == 0);
}

static void testFestivals() {
  struct Window { uint32_t start; uint32_t end; Festival festival; const char* title; };
  constexpr Window windows[] = {
    {1704067200, 1704326400, FEST_NEW_YEAR, "元旦快乐"},       // Jan 1–3, 2024
    {1706140800, 1708300800, FEST_SPRING, "春节快乐"},         // Jan 25–Feb 18
    {1717200000, 1717459200, FEST_CHILDREN, "儿童节快乐"},     // Jun 1–3
    {1726358400, 1727740800, FEST_MID_AUTUMN, "中秋快乐"},     // Sep 15–30
    {1734998400, 1735257600, FEST_XMAS, "圣诞快乐"}            // Dec 24–26
  };
  for (const auto& window : windows) {
    for (int16_t offsetMin : {0, 480, -300}) {
      const uint32_t start = int64_t{window.start} - offsetMin * 60;
      const uint32_t end = int64_t{window.end} - offsetMin * 60;
      assert(detectFestival(start - 1, offsetMin).festival == FEST_NONE);
      const auto festival = detectFestival(start, offsetMin);
      assert(festival.festival == window.festival && festival.bonusFish == 2);
      assert(std::strcmp(festival.title, window.title) == 0);
      assert(detectFestival(end - 1, offsetMin).festival == window.festival);
      assert(detectFestival(end, offsetMin).festival == FEST_NONE);
      assert(detectFestival(end, offsetMin).bonusFish == 0);
    }
  }
  assert(detectFestival(0, 480).festival == FEST_NONE);
  assert(detectFestival(100, -300).festival == FEST_NONE);  // local Dec 31, 1969
  assert(detectFestival(1704067199, 480).festival == FEST_NEW_YEAR);
  assert(detectFestival(1704067199, 0).festival == FEST_NONE);
  assert(detectFestival(1709164800, 480).festival == FEST_NONE);  // leap day
}

int main() {
  testBranches();
  testRescue();
  testBoss();
  testCalibratedDodge();
  testV35RewardsAndCalendar();
  testQuestions();
  testShopChestAndCodex();
  testDayLog();
  testFestivals();
  std::puts("PASS: 9 WordPet gameplay v3/v3.5 test groups");
}
