#include "storage_v2.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <random>
#include <vector>

static std::mt19937 randomGenerator(0x574F5244);
static uint32_t randomWord() { return randomGenerator(); }

static void seedWord(WordPetEngine& engine, uint16_t index, uint8_t box, uint16_t due,
                     uint8_t lapses = 0, uint8_t history = 0) {
  engine.words[index] = {due, box, lapses, history};
}

static void testLeitnerSchedule() {
  constexpr uint8_t intervals[] = {0, 1, 2, 4, 7, 14, 30, 60};
  assert(std::equal(std::begin(intervals), std::end(intervals), LEITNER_INTERVALS));
  WordPetEngine engine;
  engine.reset(1);
  assert(engine.words[0].box == 0 && engine.words[0].dueDay == 0xFFFF);
  assert(engine.startDailyExpedition(1, nullptr) == 1);
  auto* item = engine.currentItem();
  assert(item->isNew && !item->isDue && !item->flashcardDone && item->hp == 3 && item->maxHp == 3);
  engine.markIntroSeen();
  assert(item->flashcardDone);
  assert(engine.currentQuestionType() == Q_EN_TO_CN);
  assert(!engine.submitAnswer(true, Q_FILL_BLANK).correct);
  assert(!engine.submitAnswer(true).monsterDefeated);
  assert(engine.currentQuestionType() == Q_CN_TO_EN);
  assert(!engine.submitAnswer(true).monsterDefeated);
  assert(engine.currentQuestionType() == Q_FILL_BLANK);
  assert(engine.words[0].box == 0 && !engine.firstAnsweredToday(0));
  auto first = engine.submitAnswer(true);
  assert(first.promoted && first.monsterDefeated && first.fishGained == 2);
  assert(engine.words[0].box == 1 && engine.words[0].dueDay == 2 && engine.words[0].hist == 1);
  assert(engine.summary.answered == 3 && engine.summary.correct == 3 && engine.summary.newLearned == 1);

  struct Review { uint16_t day; uint8_t box; QuestionType type; };
  constexpr Review reviews[] = {
    {2, 2, Q_EN_TO_CN}, {4, 3, Q_EN_TO_CN}, {8, 3, Q_EN_TO_CN},
    {12, 4, Q_CN_TO_EN}, {19, 5, Q_FILL_BLANK}, {33, 6, Q_CN_TO_EN},
    {63, 7, Q_CN_TO_EN}, {123, 7, Q_CN_TO_EN}
  };
  unsigned nextReview = 0;
  for (uint16_t day = 2; day <= 123; ++day) {
    assert(engine.tickUptime(WordPetEngine::DAY_UPTIME_S));
    assert(engine.day.studyDay == day && !engine.firstAnsweredToday(0));
    if (reviews[nextReview].day != day) {
      assert(engine.countDueWords() == 0);
      continue;
    }
    auto review = reviews[nextReview++];
    assert(engine.countDueWords() == 1 && engine.countOverdueWords() == 0);
    assert(engine.startDailyExpedition(1, nullptr) == 1 && engine.currentItem()->isDue);
    const uint8_t priorBox = engine.words[0].box;
    auto result = engine.submitAnswer(true, review.type);
    assert(result.correct && result.monsterDefeated && result.promoted == (review.box > priorBox));
    assert(engine.words[0].box == review.box);
    assert(engine.words[0].dueDay == day + intervals[review.box]);
    assert(engine.firstAnsweredToday(0));
  }
  assert(nextReview == std::size(reviews) && engine.words[0].hist == 0xFF);

  // Fill-in-the-blank also clears the production gate.
  seedWord(engine, 0, 3, engine.day.studyDay);
  engine.tickUptime(WordPetEngine::DAY_UPTIME_S);
  engine.startDailyExpedition(1, nullptr);
  assert(engine.submitAnswer(true, Q_FILL_BLANK).promoted && engine.words[0].box == 4);
}

static void testStudyDay() {
  WordPetEngine engine;
  for (int i = 0; i < 20; ++i) assert(!engine.onColdBoot() && engine.day.studyDay == 1);
  assert(!engine.tickUptime(57599));
  assert(engine.day.uptimeSinceAdvanceS == 57599);
  engine.startDailyExpedition(1, nullptr);
  engine.submitAnswer(true);
  engine.cancelExpedition();
  assert(!engine.onColdBoot());
  engine.startDailyExpedition(1, nullptr);
  for (int i = 0; i < 3; ++i) engine.submitAnswer(true);
  assert(engine.expeditionFinished && !engine.currentItem());
  assert(engine.day.expToday == 1 && engine.day.goldenLeft == 1 && (engine.day.dayFlags & 1));
  assert(engine.firstAnsweredToday(0));
  const auto hunger = engine.pet.hunger;
  assert(engine.onColdBoot() && engine.day.studyDay == 2 && engine.day.totalDays == 2);
  assert(engine.day.expToday == 0 && engine.day.goldenLeft == 2 && engine.day.dayFlags == 0);
  assert(engine.pet.hunger == hunger - 30 && engine.day.uptimeSinceAdvanceS == 0);
  assert(!engine.firstAnsweredToday(0) && engine.newStudiedToday == 0 && !engine.onColdBoot());
  engine.pet.hunger = 15;
  assert(!engine.tickUptime(57599) && engine.tickUptime(1));
  assert(engine.day.studyDay == 3 && engine.pet.hunger == 0 && engine.day.uptimeSinceAdvanceS == 0);
}

static void testCalendarDay() {
  WordPetEngine engine;
  uint32_t anchor = 0;
  constexpr uint32_t boundary = 20000 * 86400u - 4 * 3600;
  assert(WordPetEngine::localStudyCalendarDay(0, 480) == 0);
  assert(WordPetEngine::localStudyCalendarDay(boundary - 1, 480) == 19999);
  assert(WordPetEngine::localStudyCalendarDay(boundary, 480) == 20000);
  assert(WordPetEngine::localStudyCalendarDay(20000 * 86400u + 9 * 3600, -300) == 20000);
  assert(!engine.advanceIfCalendarDayChanged(0, 480, anchor) && anchor == 0);
  assert(!engine.advanceIfCalendarDayChanged(boundary - 1, 480, anchor) && anchor == 19999);
  assert(engine.day.studyDay == 1);
  engine.startDailyExpedition(1, nullptr);
  assert(engine.advanceIfCalendarDayChanged(boundary, 480, anchor));
  assert(anchor == 20000 && engine.day.studyDay == 2 && !engine.currentItem());
  assert(!engine.advanceIfCalendarDayChanged(boundary + 60, 480, anchor));
  assert(!engine.advanceIfCalendarDayChanged(boundary - 60, 480, anchor) && anchor == 20000);
  assert(engine.advanceIfCalendarDayChanged(boundary + 3 * 86400, 480, anchor));
  assert(anchor == 20003 && engine.day.studyDay == 3);
}

static void testWrongAndPractice() {
  WordPetEngine engine;
  engine.reset(2);
  seedWord(engine, 0, 7, 1, 31, 0b10110101);
  engine.startDailyExpedition(2, nullptr);
  assert(engine.currentItem()->maxHp == 2);
  auto unknown = engine.submitAnswer(true, Q_CN_TO_EN, true);
  assert(!unknown.correct && engine.pet.mood == 85 && engine.stat.answered == 1);
  assert(engine.words[0].box == 5 && engine.words[0].lapses == 31);
  assert(engine.words[0].dueDay == 2 && engine.words[0].hist == 0b01101010);
  assert(engine.firstAnsweredToday(0));
  engine.submitAnswer(false);
  assert(engine.pet.mood == 79 && engine.words[1].box == 1 && engine.words[1].lapses == 1);
  assert(engine.words[1].dueDay == engine.day.studyDay && engine.firstAnsweredToday(1));
  assert(engine.countWeakWords() == 2 && engine.countDueWords() == 1);
  assert(engine.countUnansweredDueWords() == 0);
  assert(engine.itemCount == 4);
  assert(engine.currentItem()->wordIdx == 0 && engine.currentItem()->isRequeue);
  assert(engine.earlyCorrectCounter == 0 && engine.pet.fish == 5 && engine.pet.exp == 0);
  const auto retry = engine.submitAnswer(true);
  assert(retry.monsterDefeated && !retry.promoted && retry.fishGained == 0 && retry.expGained == 0);
  assert(engine.words[0].box == 5 && engine.words[0].lapses == 31 && engine.words[0].dueDay == 2);
  assert(engine.words[0].hist == 0b01101010 && engine.earlyCorrectCounter == 0);
  const auto* item = engine.currentItem();
  assert(item->wordIdx == 1 && item->isRequeue && item->requeuedOnce);
  assert(item->hp == 1 && item->maxHp == 1 && !item->isNew && !item->isDue);
  assert(item->flashcardDone && item->firstOfDayDone);
  assert(!engine.submitAnswer(false, true).correct);
  assert(engine.itemCount == 4 && engine.expeditionFinished && !engine.currentItem());
  assert(engine.words[1].box == 1 && engine.words[1].lapses == 1 && engine.words[1].hist == 0);

  engine.startDailyExpedition(2, nullptr);
  assert(engine.currentItem()->firstOfDayDone && !engine.currentItem()->isDue);
  unsigned gained = 0;
  for (int i = 0; i < 4; ++i) {
    const auto result = engine.submitAnswer(true);
    assert(!result.promoted && result.expGained == 0);
    assert(result.fishGained == (i == 2 ? 1 : 0));
    gained += result.fishGained;
  }
  assert(gained == 1 && engine.earlyCorrectCounter == 1);
  assert(engine.words[0].box == 5 && engine.words[1].box == 1 && engine.words[1].hist == 0);
  assert(engine.startFreePractice(2, true, nullptr) == 2);
  assert(engine.submitAnswer(true).fishGained == 0 && engine.submitAnswer(true).fishGained == 1);
  assert(engine.words[0].box == 5 && engine.words[1].box == 1);
  assert(engine.day.expToday == 2 && engine.day.goldenLeft == 0);

  WordPetEngine streak;
  streak.reset(1);
  seedWord(streak, 0, 1, 1, 2, 1);
  streak.startDailyExpedition(1, nullptr);
  assert(streak.submitAnswer(true).promoted && streak.firstAnsweredToday(0));
  auto secondHit = streak.submitAnswer(false);
  assert(secondHit.comboBroken && !secondHit.monsterDefeated && streak.words[0].box == 2);
  assert(streak.words[0].hist == 3 && streak.words[0].lapses == 2);
  assert(streak.currentItem()->isRequeue && streak.itemCount == 2);
  streak.earlyCorrectCounter = 2;
  assert(streak.submitAnswer(true).fishGained == 0 && streak.earlyCorrectCounter == 2);
  assert(streak.expeditionFinished);

  engine.reset(WP_MAX_WORDS);
  for (uint16_t i = 0; i < WP_MAX_WORDS; ++i) {
    seedWord(engine, i, 1, 2);
    engine.markFlashcardKnown(i);
  }
  assert(engine.startDailyExpedition(WP_MAX_WORDS, nullptr) == WP_MAX_WORDS);
  for (uint16_t i = 0; i < WP_MAX_WORDS; ++i) {
    assert(!engine.currentItem()->isRequeue);
    engine.submitAnswer(false, true);
  }
  assert(engine.expeditionFinished && engine.itemCount == WP_MAX_WORDS);
}

static void testExpeditionSelectionAndFlashcards() {
  WordPetEngine engine;
  engine.reset(30);
  assert(engine.cfg.newPerDay == 10);
  engine.cfg.newPerDay = 5;
  engine.day.studyDay = 10;
  for (uint16_t i = 0; i < 17; ++i) seedWord(engine, i, 1, 9);
  seedWord(engine, 13, 2, 2, 2);
  seedWord(engine, 16, 2, 2, 5);
  seedWord(engine, 29, 7, 60);
  assert(engine.countDueWords() == 17 && engine.countOverdueWords() == 17);
  assert(engine.startFlashcardDeck(30, randomWord) == 30);
  engine.markFlashcardKnown(25);
  engine.markFlashcardKnown(29);
  assert(engine.words[25].box == 0 && engine.words[25].dueDay == 0xFFFF && engine.words[29].box == 7);
  while (engine.currentItem()) engine.advanceFlashcard();
  assert(engine.startDailyExpedition(30, nullptr) == 21);
  assert(engine.items[0].wordIdx == 16 && engine.items[1].wordIdx == 13);
  assert(engine.items[0].hp == 2 && engine.items[1].hp == 2 && engine.items[2].hp == 1);
  assert(engine.items[14].isDue && engine.items[15].isNew && engine.items[15].wordIdx == 25);
  assert(engine.items[20].wordIdx == 29 && !engine.items[20].isDue);
  for (auto i = 0u; i < engine.itemCount; ++i) {
    for (auto j = i + 1; j < engine.itemCount; ++j) assert(engine.items[i].wordIdx != engine.items[j].wordIdx);
  }
  while (engine.currentItem()) engine.submitAnswer(false, true);
  assert(engine.newStudiedToday == 5);
  engine.startDailyExpedition(30, nullptr);
  for (auto i = 0u; i < engine.itemCount; ++i) assert(!engine.items[i].isNew);

  engine.reset(10);
  engine.cfg.newPerDay = 0;
  for (uint16_t i = 0; i < 10; ++i) seedWord(engine, i, 3, 10);
  seedWord(engine, 7, 6, 12, 4);
  seedWord(engine, 9, 1, 12);
  assert(engine.startDailyExpedition(10, nullptr) == 8);
  assert(engine.items[0].wordIdx == 7 && engine.items[1].wordIdx == 9);
  assert(engine.items[0].maxHp == 2 && !engine.items[0].isDue);
  assert(engine.startFreePractice(10, true, nullptr) == 1 && engine.currentItem()->wordIdx == 7);
  engine.markFlashcardKnown(8);
  assert(engine.startFreePractice(10, false, randomWord) == 10 && engine.currentItem()->wordIdx == 8);
  assert(engine.startFlashcardDeck(WP_MAX_WORDS, randomWord) == WP_MAX_WORDS);
  assert(engine.startDailyExpedition(0, nullptr) == 0 && !engine.currentItem());
}

static void testDynamicLimitsAndFishCap() {
  struct Selection { uint16_t overdue, reviews, newWords; };
  for (auto row : {Selection{0, 0, 10}, {14, 14, 10}, {30, 15, 10}, {31, 16, 10},
                   {59, 30, 10}, {60, 30, 10}, {61, 30, 5}, {90, 30, 5}, {91, 30, 0}}) {
    WordPetEngine engine;
    engine.reset(120);
    engine.day.studyDay = 2;
    for (uint16_t i = 0; i < row.overdue; ++i) {
      seedWord(engine, i, 1, 1);
      engine.markFlashcardKnown(i);
    }
    assert(engine.startDailyExpedition(120, nullptr) == row.reviews + row.newWords);
    for (uint16_t i = 0; i < row.reviews; ++i) assert(engine.items[i].isDue);
    for (uint16_t i = row.reviews; i < engine.itemCount; ++i) assert(engine.items[i].isNew);
  }
  WordPetEngine engine;
  engine.reset(5);
  engine.miniFishCapRemaining = 1;
  engine.earlyCorrectCounter = 2;
  engine.startFreePractice(5, false, nullptr);
  assert(engine.submitAnswer(true).fishGained == 1 && engine.miniFishCapRemaining == 0);
  for (uint8_t i = 0; i < 4; ++i) assert(engine.submitAnswer(true).fishGained == 0);
  assert(engine.pet.fish == 6 && engine.pet.exp == 0);
  engine.pet.fish = UINT16_MAX - 1;
  assert(engine.grantCappedFish(5) == 1 && engine.grantCappedFish(1) == 0);
  assert(engine.pet.fish == UINT16_MAX);
}

static void testGoldenAndLevel() {
  WordPetEngine engine;
  engine.reset(3);
  for (uint16_t i = 0; i < 3; ++i) {
    engine.pet.exp = 0;
    seedWord(engine, i, 1, 1);
    engine.startDailyExpedition(i + 1, nullptr);
    assert(engine.summary.wasGolden == (i < 2));
    assert(engine.submitAnswer(true).fishGained == (i < 2 ? 2 : 1));
    while (engine.currentItem()) engine.submitAnswer(false, true);
  }
  assert(engine.pet.fish == 10 && engine.day.expToday == 3);

  engine.reset(2);
  seedWord(engine, 0, 1, 1);
  seedWord(engine, 1, 1, 1);
  engine.pet.exp = 39;
  engine.startDailyExpedition(2, nullptr);
  assert(engine.submitAnswer(true).fishGained == 5);
  assert(engine.pet.lv == 2 && engine.pet.exp == 11 && engine.pet.stage == 0);
  engine.cancelExpedition();
  assert(engine.day.expToday == 0 && engine.day.goldenLeft == 1);
  engine.startDailyExpedition(2, nullptr);
  assert(engine.submitAnswer(true).fishGained == 2 && engine.day.goldenLeft == 0);
  assert(expForNextLevel(1) == 40 && expForNextLevel(2) == 65 && expForNextLevel(255) == 6390);
}

static void testEvolution() {
  WordPetEngine engine;
  engine.reset(220);
  engine.pet.lv = 255;
  engine.pet.exp = 65535;
  assert(engine.evaluateStage() == 0);
  for (uint16_t i = 0; i < 8; ++i) seedWord(engine, i, 2, 200);
  engine.extraBox2 = 1;
  assert(engine.evaluateStage() == 0 && engine.countWordsInBoxAtLeast(2) == 8);
  seedWord(engine, 8, 1, 1);
  engine.startDailyExpedition(220, nullptr);
  auto result = engine.submitAnswer(true);
  assert(result.evolved && result.prevStage == 0 && result.newStage == 1 && engine.summary.evolved);
  for (uint16_t i = 0; i < 59; ++i) seedWord(engine, i, 4, 200);
  assert(engine.evaluateStage() == 1);
  engine.extraBox4 = 1;
  assert(engine.evaluateStage() == 2 && engine.countWordsInBoxAtLeast(4) == 59);
  for (uint16_t i = 0; i < 199; ++i) seedWord(engine, i, 5, 200);
  assert(engine.evaluateStage() == 2);
  engine.extraBox5 = 1;
  assert(engine.evaluateStage() == 3 && engine.countWordsInBoxAtLeast(5) == 199);
  engine.vocabCount = 0;
  engine.extraBox2 = engine.extraBox4 = engine.extraBox5 = 0;
  assert(engine.evaluateStage() == 3);
}

static void testCrossSlots() {
  std::array<unsigned, 4> totals{};
  std::array<unsigned, 4> tiedTotals{};
  for (unsigned i = 0; i < 1000; ++i) {
    uint16_t widths[] = {60, 61, 62, 63};
    std::rotate(widths, widths + i % 4, widths + 4);
    uint8_t slots[4];
    uint8_t correct;
    bool fallback;
    assignCrossSlots(widths, 0, randomWord, slots, correct, fallback);
    assert(correct < 4 && slots[correct] == 0 && !fallback);
    assert(widths[slots[SLOT_UP]] >= 62 && widths[slots[SLOT_DOWN]] >= 62);
    assert(widths[slots[SLOT_LEFT]] <= 61 && widths[slots[SLOT_RIGHT]] <= 61);
    ++totals[correct];

    const uint16_t ties[] = {66, 66, 66, 66};
    assignCrossSlots(ties, 0, randomWord, slots, correct, fallback);
    assert(correct < 4 && slots[correct] == 0 && !fallback);
    ++tiedTotals[correct];
  }
  for (unsigned count : totals) assert(count >= 200 && count <= 300);
  for (unsigned count : tiedTotals) assert(count >= 200 && count <= 300);
  std::printf("Cross slots (up/right/down/left): %u/%u/%u/%u over 1000 trials\n",
              totals[0], totals[1], totals[2], totals[3]);
  std::printf("Equal widths (up/right/down/left): %u/%u/%u/%u over 1000 trials\n",
              tiedTotals[0], tiedTotals[1], tiedTotals[2], tiedTotals[3]);

  uint8_t slots[4];
  uint8_t correct;
  bool fallback;
  const uint16_t chinese[] = {156, 143, 120, 72};
  assignCrossSlots(chinese, 2, randomWord, slots, correct, fallback);
  assert(fallback);
  assignCrossSlots(chinese, 2, randomWord, slots, correct, fallback, 120);
  assert(!fallback);
  const uint16_t onlyWide[] = {155, 153, 72, 68};
  assignCrossSlots(onlyWide, 0, randomWord, slots, correct, fallback);
  assert(!fallback);
}

static void testMigrationAndFileRecovery() {
  WordPetEngine engine;
  const uint8_t mastery[] = {0, 1, 2, 3, 4, 5, 255};
  const uint8_t wrongs[] = {255, 1, 2, 3, 4, 5, 6};
  constexpr uint16_t count = std::size(mastery);
  engine.migrateFromV1(count, mastery, wrongs, 11, 170, 72, 31, 53, 364, 64, 0);
  assert(engine.pet.lv == 11 && engine.pet.exp == 170 && engine.pet.hunger == 72 && engine.pet.mood == 31);
  assert(engine.pet.fish == 53 && engine.stat.correct == 364 && engine.stat.bestCombo == 64);
  assert(engine.cfg.sound == 0 && engine.pet.stage == 0 && engine.words[0].lapses == 31);
  const uint8_t boxes[] = {0, 1, 1, 2, 2, 3, 3};
  const uint16_t due[] = {0xFFFF, 1, 1, 2, 2, 3, 3};
  for (uint16_t i = 0; i < count; ++i) {
    assert(engine.words[i].box == boxes[i] && engine.words[i].dueDay == due[i]);
    assert(engine.words[i].lapses == std::min<uint8_t>(31, wrongs[i]));
  }

  constexpr uint32_t packCrc = 0x12345678;
  constexpr std::size_t size = wordStateFileSize(count);
  const uint8_t crcInput[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  assert(wpCrc32(crcInput, sizeof(crcInput)) == 0xCBF43926u);
  std::array<uint8_t, size> primary{}, backup{};
  WordState loaded[count]{};
  assert(serializeWordStates(engine.words, count, packCrc, backup.data(), backup.size()) == size);
  assert(std::memcmp(backup.data(), "WPS1\7\0\x78\x56\x34\x12", 10) == 0);
  assert(backup[14] == 0xFF && backup[15] == 0xFF && backup[16] == (31 << 3));
  engine.words[1].dueDay = 0x2345;
  engine.words[1].hist = 0xF3;
  assert(serializeWordStates(engine.words, count, packCrc, primary.data(), primary.size()) == size);
  assert(serializeWordStates(engine.words, count, packCrc, primary.data(), primary.size() - 1) == 0);
  assert(deserializeWordStatesWithFallback(primary.data(), size, backup.data(), size, count, packCrc, loaded));
  assert(loaded[1].hist == 0xF3 && loaded[1].dueDay == 0x2345);
  assert(!deserializeWordStates(primary.data(), size, count - 1, packCrc, loaded));
  assert(!deserializeWordStates(primary.data(), size, count, packCrc + 1, loaded));
  assert(!deserializeWordStates(primary.data(), size - 1, count, packCrc, loaded));
  for (std::size_t i = 0; i < size; ++i) {
    auto corrupted = primary;
    corrupted[i] ^= 1;
    assert(!deserializeWordStates(corrupted.data(), size, count, packCrc, loaded));
  }
  assert(loaded[1].hist == 0xF3);
  primary.back() ^= 1;
  assert(deserializeWordStatesWithFallback(primary.data(), size, backup.data(), size, count, packCrc, loaded));
  for (uint16_t i = 0; i < count; ++i) {
    assert(loaded[i].dueDay == due[i] && loaded[i].box == boxes[i]);
    assert(loaded[i].hist == 0 && loaded[i].lapses == std::min<uint8_t>(31, wrongs[i]));
  }
  backup.back() ^= 1;
  assert(!deserializeWordStatesWithFallback(primary.data(), size, backup.data(), size, count, packCrc, loaded));

  std::vector<uint8_t> maxFile(wordStateFileSize(WP_MAX_WORDS));
  assert(serializeWordStates(engine.words, WP_MAX_WORDS, packCrc, maxFile.data(), maxFile.size()) == maxFile.size());
  assert(deserializeWordStates(maxFile.data(), maxFile.size(), WP_MAX_WORDS, packCrc, engine.words));
}

static void testSaveBatch() {
  WordPetSaveBatch batch;
  assert(!batch.shouldFlush(60000) && batch.shouldFlush(0, true));
  for (int i = 0; i < 9; ++i) batch.markDirty();
  assert(!batch.shouldFlush(59999) && batch.shouldFlush(60000));
  batch.markDirty();
  assert(batch.shouldFlush(1));
  batch.saved(UINT32_MAX - 20000);
  batch.markDirty();
  assert(!batch.shouldFlush(39998) && batch.shouldFlush(39999));
  batch.saved(40000);
  assert(batch.dirtyCount == 0 && batch.lastSaveMs == 40000);
}

int main() {
  testLeitnerSchedule();
  testStudyDay();
  testCalendarDay();
  testWrongAndPractice();
  testExpeditionSelectionAndFlashcards();
  testDynamicLimitsAndFishCap();
  testGoldenAndLevel();
  testEvolution();
  testCrossSlots();
  testMigrationAndFileRecovery();
  testSaveBatch();
  std::puts("PASS: 11 WordPet engine and storage test groups");
}
