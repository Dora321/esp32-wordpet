#include <cassert>
#include <cstdio>
#include <cstring>

#include "gameplay_v3.h"

using namespace wp_growth;

static_assert(sizeof(PetSaveV2) == 12 && sizeof(DaySaveV2) == 20);
static_assert(sizeof(StatSaveV2) == 12 && sizeof(CfgSaveV2) == 4 && sizeof(WordState) == 4);
static_assert(sizeof(GameplaySaveV3) == 148 && sizeof(GameplaySaveV35) == 51 && sizeof(GrowthSaveV36) == 67);

static void testPromotionAndHatching() {
  constexpr uint8_t expected[] = {0, 1, 3, 6, 11, 19, 31, 51};
  GrowthSaveV36 allBoxes;
  for (uint8_t box = 1; box < 8; ++box) {
    assert(addPromotion(allBoxes, box - 1, box) == expected[box] - expected[box - 1]);
    assert(cumGpForBox(box) == expected[box] && allBoxes.gp == expected[box]);
    assert(!addPromotion(allBoxes, box, box) && !addPromotion(allBoxes, box, box - 1));
  }
  assert(cumGpForBox(0) == 0 && cumGpForBox(255) == 0 && !addPromotion(allBoxes, 0, 255));
  allBoxes.gp = UINT32_MAX - 1;
  assert(addPromotion(allBoxes, 6, 7) == 1 && addPromotion(allBoxes, 6, 7) == 0);

  WordPetEngine engine;
  engine.reset(5);
  GrowthSaveV36 growth;
  migrate(engine, growth, 0, 0, 0, false);
  assert(eggProgress(growth) == 0 && growth.companionDays == 0);
  assert(eggProgress(growth, 1) == 30 && eggProgress(growth, 5) == 60);
  assert(engine.startDailyExpedition(5, nullptr) == 5);
  while (auto* item = engine.currentItem()) {
    const uint16_t index = item->wordIdx;
    const uint8_t oldBox = engine.words[index].box;
    if (!engine.submitAnswer(true).promoted) continue;
    assert(addPromotion(growth, oldBox, engine.words[index].box) == 1);
    assert(eggProgress(growth) == (growth.gp == 5 ? 60 : 30));
  }
  assert(engine.expeditionFinished && completeRound(engine, growth) == 6);
  assert(growth.companionDays == 1 && eggProgress(growth) == 90 && evaluateStage(engine, growth) == 0);
  assert(engine.onColdBoot() && engine.day.studyDay == 2);
  engine.startDailyExpedition(5, nullptr);
  while (auto* item = engine.currentItem()) {
    const uint16_t index = item->wordIdx;
    const uint8_t oldBox = engine.words[index].box;
    if (engine.submitAnswer(true).promoted) addPromotion(growth, oldBox, engine.words[index].box);
  }
  completeRound(engine, growth);
  assert(growth.companionDays == 2 && evaluateStage(engine, growth) == 1);
  completeRound(engine, growth);
  assert(growth.companionDays == 2);
  assert(computeStageFromGp(growth, 0, 2) == 1);
  growth.gp = 799;
  assert(evaluateStage(engine, growth) == 1);
  growth.gp = 800;
  assert(evaluateStage(engine, growth) == 2);
  GameplayV3 gameplay;
  assert(gameplay.evaluateBranch(engine) == BRANCH_NONE);
  growth.gp = 3999;
  assert(evaluateStage(engine, growth) == 2);
  growth.gp = 4000;
  assert(evaluateStage(engine, growth) == 3 && gameplay.evaluateBranch(engine) != BRANCH_NONE);
  growth.gp = 0;
  assert(evaluateStage(engine, growth) == 3);

  GrowthSaveV36 missedDay;
  missedDay.gp = 3;
  missedDay.lastCompanionDay = 2;
  missedDay.companionDays = 1;
  assert(computeStageFromGp(missedDay, 0, 2) == 1);
}

static void testQuestsAndStreaks() {
  uint8_t shields = 0;
  bool chosen[11]{};
  for (uint16_t day = 1; day <= 365; ++day) {
    GrowthSaveV36 a, b;
    rollQuests(a, day, shields);
    rollQuests(b, day, shields);
    assert(std::memcmp(a.questId, b.questId, 3) == 0);
    assert(a.questId[0] == ROUND && a.questId[1] >= COMBO && a.questId[1] <= QUICK);
    assert(a.questId[2] >= PET && a.questId[2] <= CODEX);
    for (uint8_t i = 0; i < 3; ++i) chosen[a.questId[i]] = true;
  }
  for (bool seen : chosen) assert(seen);

  WordPetEngine engine;
  GrowthSaveV36 growth;
  rollQuests(growth, 1, shields);
  growth.questId[1] = COMBO;
  growth.questId[2] = CARD;
  growth.perfectStreak = growth.bestPerfectStreak = 6;
  assert(progressQuest(engine, growth, shields, QUICK) == NO_CHANGE);
  assert(progressQuest(engine, growth, shields, COMBO, 4, true) == PROGRESS);
  assert(progressQuest(engine, growth, shields, COMBO, 3, true) == NO_CHANGE);
  assert(progressQuest(engine, growth, shields, ROUND) == COMPLETE && engine.pet.fish == 7);
  assert(progressQuest(engine, growth, shields, ROUND) == NO_CHANGE);
  assert(progressQuest(engine, growth, shields, COMBO, 5, true) == COMPLETE && engine.pet.fish == 9);
  assert(progressQuest(engine, growth, shields, CARD, 2) == PROGRESS);
  assert(progressQuest(engine, growth, shields, CARD) == PERFECT);
  assert(engine.pet.fish == 14 && growth.fishToday == 9 && growth.questBits == 7);
  assert(growth.perfectStreak == 7 && growth.bestPerfectStreak == 7 && shields == 1);
  growth.lastCompanionDay = 1;
  rollQuests(growth, 10, shields);
  assert(growth.perfectStreak == 7 && shields == 1 && growth.questBits == 0 && growth.fishToday == 0);
  rollQuests(growth, 11, shields); // Missed learning day freezes the streak.
  assert(growth.perfectStreak == 7 && shields == 1);
  growth.lastCompanionDay = 11;
  rollQuests(growth, 12, shields);
  assert(growth.perfectStreak == 7 && shields == 0);
  growth.lastCompanionDay = 12;
  rollQuests(growth, 13, shields);
  assert(growth.perfectStreak == 3 && growth.bestPerfectStreak == 7);
  rollQuests(growth, 13, shields);
  assert(growth.perfectStreak == 3);
}

static void testFish() {
  WordPetEngine engine;
  GrowthSaveV36 growth;
  GameplayV3 gameplay;
  rollQuests(growth, 1, gameplay.v35.streakShields);
  for (uint8_t round = 1; round <= 3; ++round) {
    engine.day.expToday = round;
    assert(completeRound(engine, growth) == (round == 1 ? 6 : round == 2 ? 3 : 1));
  }
  assert(growth.companionDays == 1 && growth.fishToday == 10);
  assert(gameplay.grantMiniFish(engine, growth, 3) == 3);
  assert(gameplay.grantMiniFish(engine, growth, 5) == 2);
  assert(gameplay.grantMiniFish(engine, growth, 1) == 0);
  assert(grantDailyFish(engine, growth, 50) == 15);
  gameplay.v35.dailyMiniFish = 0;
  assert(!gameplay.grantMiniFish(engine, growth, 1));
  assert(growth.fishToday == 30 && engine.pet.fish == 35);
  engine.reset(1);
  engine.words[0] = {1, 1, 0, 0};
  engine.pet.lv = 4;
  engine.pet.exp = expForNextLevel(4) - 1;
  engine.startDailyExpedition(1, nullptr);
  assert(engine.submitAnswer(true).fishGained == 10 && engine.pet.lv == 5 && engine.pet.fish == 15);
  assert(growth.fishToday == 30);

  engine.pet.fish = 181;
  GrowthSaveV36 migrated;
  migrate(engine, migrated, 20, 3, 1);
  assert(migrated.fishVault == 31 && engine.pet.fish == 150);
  engine.pet.fish = 181;
  assert(recoverVaultMigration(engine, migrated) && engine.pet.fish == 150);
  migrate(engine, migrated, 200, 3, 1); // Migration is idempotent.
  assert(migrated.gp == 20 && migrated.fishVault == 31);
  assert(releaseVault(engine, migrated) == 10 && engine.pet.fish == 160 && migrated.fishVault == 21);
  engine.pet.fish = UINT16_MAX - 1;
  assert(releaseVault(engine, migrated) == 1 && migrated.fishVault == 20);
  assert(releaseVault(engine, migrated) == 0 && grantDailyFish(engine, migrated, 5) == 0);
  assert(engine.pet.fish == UINT16_MAX && migrated.fishToday == 0);
}

static void testAccessoriesAndPlaque() {
  WordPetEngine engine;
  GrowthSaveV36 growth;
  assert(ACCESSORY_COUNT == 12);
  engine.pet.fish = 500;
  for (uint8_t i = 0; i < ACCESSORY_COUNT; ++i) {
    growth.companionDays = ACCESSORIES[i].day - 1;
    unlockMilestones(growth);
    assert(!wearAccessory(engine, growth, i));
    ++growth.companionDays;
    unlockMilestones(growth);
    const uint16_t before = engine.pet.fish;
    assert(wearAccessory(engine, growth, i) && growth.equipped[ACCESSORIES[i].slot] == i + 1);
    assert(engine.pet.fish == before - ACCESSORIES[i].price);
    assert(wearAccessory(engine, growth, i) && !growth.equipped[ACCESSORIES[i].slot]);
  }
  assert(growth.accessoryOwned == 0xFFF);
  assert(wearAccessory(engine, growth, 0) && wearAccessory(engine, growth, 1));
  assert(growth.equipped[0] == 2 && growth.equipped[1] == 1);
  assert(wearAccessory(engine, growth, 2) && growth.equipped[0] == 3 && growth.equipped[1] == 1);
  assert(!wearAccessory(engine, growth, 12));
  assert(std::strcmp(companionTitle(6), "") == 0 && std::strcmp(companionTitle(7), "初露锋芒") == 0);
  assert(std::strcmp(companionTitle(30), "坚持一个月") == 0 && std::strcmp(companionTitle(90), "词海星旅") == 0);

  engine.pet.fish = 250;
  assert(plaquePrice(0) == 100 && upgradePlaque(engine, growth) && engine.pet.fish == 150);
  assert(plaquePrice(1) == 150 && upgradePlaque(engine, growth) && engine.pet.fish == 0);
  assert(growth.plaqueLevel == 2 && !upgradePlaque(engine, growth));
  growth.plaqueLevel = 1309;
  engine.pet.fish = UINT16_MAX;
  assert(plaquePrice(1309) == 65550 && upgradePlaque(engine, growth));
  assert(growth.plaqueLevel == 1309 && growth.plaquePaid == UINT16_MAX && engine.pet.fish == 0);
  engine.pet.fish = 16;
  assert(upgradePlaque(engine, growth) && growth.plaqueLevel == 1310 && engine.pet.fish == 1);
}

static void testShelfMigration() {
  ShelfStats shelf[4];
  for (uint8_t i = 0; i < 10; ++i) {
    shelf[0].count(1, false, true);
    shelf[1].count(i < 6 ? 5 : 0, i >= 6, i < 6);
    shelf[2].count(i < 5 ? 6 : i < 9 ? 7 : 0, false, i < 9);
    shelf[3].count(0, false, false);
  }
  assert(shelf[0].stars(10) == 1 && shelf[1].stars(10) == 3);
  assert(shelf[2].stars(10) == 6 && shelf[3].stars(10) == 0 && shelf[3].stars(0) == 0);
  assert(shelf[2].rare == 9 && shelf[2].legendary == 4);
  assert(monsterRarity(5) == 0 && monsterRarity(6) == 1 && monsterRarity(7) == 2);
  uint32_t gp = 0;
  GrowthSaveV36 growth;
  for (uint8_t i = 0; i < 4; ++i) {
    gp += shelf[i].gp;
    updateStars(growth, i, shelf[i].stars(10));
  }
  assert(growth.starBits == (1 | 3 << 3 | 6 << 6));
  WordPetEngine engine;
  engine.day.totalDays = 60;
  engine.pet.stage = 3;
  migrate(engine, growth, gp, shelf[2].rare, shelf[2].legendary);
  assert(growth.gp == (10 + 6 * 19 + 5 * 31 + 4 * 51));
  assert(growth.companionDays == 60 && growth.shinyAnnounced == 9 && growth.legendaryAnnounced == 4);
  assert(growth.accessoryOwned == 0xFF && engine.pet.stage == 3);
  assert(addPromotion(growth, 5, 6) == 12 && growth.gp == gp + 12);
}

int main() {
  testPromotionAndHatching();
  testQuestsAndStreaks();
  testFish();
  testAccessoriesAndPlaque();
  testShelfMigration();
  std::puts("PASS: 5 WordPet v3.6 growth test groups");
}
