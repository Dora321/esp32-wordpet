#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

#include "backup_v3.h"
#include "cn_font12.h"
#include "pet_palette.h"
#include "row_bands.h"
#include "vocab_pack.h"

namespace {

bool pressedPins[40]{};
constexpr uint8_t LOW = 0, INPUT = 0, INPUT_PULLUP = 1;
uint32_t millis() { return 0; }
void pinMode(uint8_t, uint8_t) {}
int digitalRead(uint8_t pin) { return pressedPins[pin] ? LOW : 1; }

} // namespace

#include "input_v2.h"

using namespace wp_rewards;

static_assert(sizeof(GameplaySaveV35) == 51 && sizeof(GrowthSaveV36) == 67);
static_assert(sizeof(RewardSaveV37) == 30 && offsetof(RewardSaveV37, reserved) == 20);
static_assert(offsetof(RewardSaveV37, badgeBits) == 16 && offsetof(RewardSaveV37, lastShopBoxDay) == 7);

namespace {

uint32_t zeroRng() { return 0; }
uint32_t rareRng() { return 89; }

void testAssets() {
  VocabProvider provider;
  provider.useBuiltIn();
  assert(provider.packCrc == 0x8CD080DBu && provider.wordCount == 600);
  const char* const labels[] = {"n.", "v.", "adj.", "adv.", "prep."};
  for (uint16_t i = 0; i < provider.wordCount; ++i) {
    VocabView word;
    assert(provider.getWord(i, word) && std::strcmp(word.pos, labels[word.posId]) == 0);
  }

  uint32_t hash = 2166136261u;
  const auto addByte = [&hash](uint8_t b) { hash = (hash ^ b) * 16777619u; };
  unsigned found = 0;
  for (uint32_t cp = 0; cp < 0x10000; ++cp) {
    uint16_t rows[12];
    if (!cnFontFind(cp, rows)) continue;
    ++found;
    addByte(cp);
    addByte(cp >> 8);
    for (int row = 0; row < 12; row += 2) {
      addByte(rows[row] >> 4);
      addByte((rows[row] << 4) | (rows[row + 1] >> 8));
      addByte(rows[row + 1]);
    }
  }
  // FNV-1a of the v3.6 code points and their original packed glyphs in order.
  assert(found == 6784 && hash == 0x2973BED8u);
}

void testInputLatch() {
  InputV2 input;
  input.begin();
  pressedPins[34] = true;
  input.update(4);
  input.update(28);
  assert(!input.justPressed(BTN_A));
  input.update(32);
  input.update(36);
  assert(input.justPressed(BTN_A) && input.heldMs(BTN_A, 36) == 7);
  pressedPins[34] = false;
  input.update(40);
  input.update(68);
  assert(input.justPressed(BTN_A) && input.hasLatchedInput() && !input.isDown(BTN_A));
  input.consumeFrame();
  assert(!input.justPressed(BTN_A) && !input.hasLatchedInput());

  pressedPins[2] = true;
  input.update(72);
  input.update(100);
  input.consumeFrame();
  input.update(140);
  assert(input.hasLatchedInput() && !input.justPressed(BTN_UP));
  input.consumeFrame();
  bool wobble = false;
  assert(input.pollCrossSubmit(144, wobble) == BTN_UP && !wobble);
  assert(input.pollCrossSubmit(148, wobble) == -1);
}

void testLightSamples() {
  WordPetEngine engine;
  engine.reset(10);
  engine.day.studyDay = 7;
  GameplayV3 gameplay;
  BossBattle boss;
  assert(gameplay.startBoss(engine, boss, 0));
  assert(!gameplay.updateLightDodge(boss, 2000, 0, 1));
  assert(!gameplay.updateLightDodge(boss, 1200, 50, 2));
  assert(boss.ambientLight == 1900);
  for (uint32_t now = 54; now < 100; now += 4) {
    assert(!gameplay.updateLightDodge(boss, 1200, now, 2));
    assert(boss.ambientLight == 1900);
  }
  assert(!gameplay.updateLightDodge(boss, 1600, 100, 3));
  assert(boss.ambientLight == 1863);
  assert(gameplay.updateLightDodge(boss, 1200, BossBattle::WAIT_MS, 4));
}

void testBands() {
  uint16_t fb[SCREEN_W * SCREEN_H]{};
  uint64_t hashes[SCREEN_H]{};
  assert(dirtyRows(fb, hashes).dirty == SCREEN_H);
  assert(dirtyRows(fb, hashes).count == 0);
  constexpr uint8_t lines[] = {0, 10, 20, 30, 39, 40, 42, 60, 80, 100};
  for (uint8_t line : lines) fb[line * SCREEN_W + SCREEN_W - 1] = 1;
  const auto merged = dirtyRows(fb, hashes);
  assert(merged.count == RowBands::MAX && merged.dirty == 10);
  assert(merged.ranges[4].first == 39 && merged.ranges[4].last == 42);
  assert(merged.ranges[7].first == 100 && merged.ranges[7].last == 100);
  assert(dirtyRows(fb, hashes).count == 0);
  for (int y = 0; y < 97; ++y) fb[y * SCREEN_W] = 1;
  assert(dirtyRows(fb, hashes).dirty == 97);
}

void testExpedition() {
  WordPetEngine engine;
  engine.reset(16);
  engine.day.studyDay = 5;
  RewardSaveV37 r;
  GrowthSaveV36 growth;
  assert(rollDay(r, 5));
  assert(!rollDay(r, 5));
  assert(engine.startDailyExpedition(16, zeroRng) >= 2);
  const TreasureTargets targets = pickTargets(r, engine, true);
  assert(engine.canPromoteItem(targets.first) && engine.canPromoteItem(targets.second));
  assert(targets.first != targets.second && pickTargets(r, engine, true).first == targets.first);

  assert(targets.at(targets.first, r.dailyBits) == TREASURE_FIRST);
  assert(settleTreasure(r, TREASURE_FIRST, false, engine, growth) == 0);
  assert(r.dailyBits == TREASURE_FIRST && r.shards == 0);
  assert(pickTargets(r, engine, false).first == NO_WORD);
  assert(settleTreasure(r, TREASURE_FIRST, true, engine, growth) == 0 && r.shards == 0);
  assert(settleTreasure(r, TREASURE_SECOND, true, engine, growth) == 0 && r.shards == 1);
  engine.startFreePractice(16, false, zeroRng);
  assert(pickTargets(r, engine, true).first == NO_WORD);
  assert(!feverPromotion(r, false, true) && !feverPromotion(r, true, false));
  for (int i = 0; i < 5; ++i) assert(feverPromotion(r, true, true));
  assert(!feverPromotion(r, true, true) && r.feverGpToday == 5);
  assert(rollDay(r, 6) && r.dailyBits == 0 && r.feverGpToday == 0);
  r.treasureOwned = ALL_TREASURES;
  growth.fishToday = 29;
  assert(settleTreasure(r, TREASURE_FIRST, true, engine, growth) == 1);
  assert(settleTreasure(r, TREASURE_SECOND, true, engine, growth) == 0 && growth.fishToday == 30);
}

void testBoxes() {
  WordPetEngine engine;
  engine.reset(10);
  engine.day.studyDay = 8;
  engine.pet.fish = 200;
  RewardSaveV37 r;
  GrowthSaveV36 growth;
  for (int i = 0; i < 5; ++i) assert(addShard(r, engine, growth) == 0 && r.boxesPending == 0);
  assert(addShard(r, engine, growth) == 0 && r.shards == 0 && r.boxesPending == 1);
  assert(buyBox(r, engine, growth) && engine.pet.fish == 160 && r.lastShopBoxDay == 8);
  assert(!buyBox(r, engine, growth) && !shopBoxAvailable(r, 10) && shopBoxAvailable(r, 11));
  engine.day.studyDay = 11;
  assert(buyBox(r, engine, growth) && engine.pet.fish == 120 && r.boxesPending == 3);
  for (int i = 0; i < 3; ++i) {
    const auto result = openBox(r, engine, growth, zeroRng);
    assert(result.kind == BoxResult::NEW_TREASURE && __builtin_popcount(r.treasureOwned) == i + 1);
  }
  assert(r.boxesOpened == 3 && r.boxesPending == 0 && r.dust == 0);
  r.treasureOwned |= 1u << 11;
  r.dust = 4;
  grantBox(r, engine, growth);
  assert(openBox(r, engine, growth, rareRng).kind == BoxResult::PITY && r.dust == 1);
  grantBox(r, engine, growth);
  const auto dust = openBox(r, engine, growth, zeroRng);
  assert(dust.kind == BoxResult::DUST && dust.amount == 1 && r.dust == 2);
  r.treasureOwned = ALL_TREASURES;
  assert(!shopBoxAvailable(r, 14));
  assert(grantBox(r, engine, growth) == 2 && r.boxesPending == 0);
  r.shards = 5;
  assert(addShard(r, engine, growth) == 2 && r.shards == 0);
  r.boxesPending = 1;
  growth.fishToday = 29;
  assert(openBox(r, engine, growth, zeroRng).amount == 1);
  assert(growth.fishToday == 30 && r.boxesPending == 0 && validSave(r));
}

void testSnacks() {
  WordPetEngine engine;
  engine.reset(10);
  engine.words[0] = {1, 4, 0, 0};
  assert(engine.startDailyExpedition(10, zeroRng));
  GrowthSaveV36 growth;
  RewardSaveV37 r;
  assert(queueSnack(r, growth, 2) && queueSnack(r, growth, 1));
  auto round = consumeSnack(r, growth, engine);
  assert(round.milk && !round.cake && engine.combo() == 2);
  assert(!round.shieldMistake(true) && round.shieldMistake(false));
  const auto outcome = engine.submitAnswer(false, engine.currentQuestionType(), false, true);
  assert(outcome.combo == 2 && !outcome.comboBroken && !outcome.correct);
  assert(engine.words[0].box == 2 && engine.words[0].lapses == 1 && engine.stat.answered == 1);
  assert(!round.shieldMistake(false) && !growth.snackCombo && !r.flags);
  assert(queueSnack(r, growth, 2) && queueSnack(r, growth, 3) && queueSnack(r, growth, 2));
  assert(growth.snackCombo == 3 && r.flags == CAKE_BUFF_PENDING);
  round = consumeSnack(r, growth, engine);
  assert(round.cake && !round.milk && engine.combo() == 3 && growth.gp == 0);
  assert((r.dailyBits & CAKE_USED) && !queueSnack(r, growth, 3));
  assert(!consumeSnack(r, growth, engine).cake && growth.gp == 0);
  assert(rollDay(r, 2) && queueSnack(r, growth, 3));
}

void testBadgesSkinsAndGift() {
  WordPetEngine engine;
  engine.reset(16);
  GrowthSaveV36 growth;
  RewardSaveV37 r;
  engine.pet.stage = 3;
  const uint16_t fishBefore = engine.pet.fish;
  engine.stat.bestCombo = 30;
  engine.stat.answered = engine.stat.monstersDefeated = 1000;
  growth.bestPerfectStreak = 7;
  growth.companionDays = 100;
  growth.shinyAnnounced = 20;
  growth.legendaryAnnounced = 10;
  assert(unlockBadges(r, engine, growth, 4, 30) == 15);
  assert(r.badgeBits == 0x7FFF && r.shards == 3 && r.boxesPending == 2 && engine.pet.fish == fishBefore);
  RewardSaveV37 complete;
  complete.treasureOwned = ALL_TREASURES;
  assert(unlockBadges(complete, engine, growth, 4, 30) == 16);
  assert(complete.badgeBits == UINT16_MAX && complete.shards == 4 && engine.pet.fish == fishBefore);
  r.flags |= BACKFILLED;
  assert(unlockBadges(r, engine, growth, 4, 30) == 0);
  unlockSkins(r, growth.companionDays);
  assert(r.skinOwned == 0x17);
  r.treasureOwned = 0xFF;
  unlockSkins(r, growth.companionDays);
  assert(r.skinOwned == 0x1F);
  r.treasureOwned = ALL_TREASURES;
  assert(unlockBadges(r, engine, growth, 4, 30) == 1 && r.badgeBits == UINT16_MAX);
  unlockSkins(r, growth.companionDays);
  assert(r.skinOwned == 0x5F);
  engine.pet.fish = 120;
  engine.day.studyDay = 29;
  assert(!equipSkin(r, engine, 5));
  engine.day.studyDay = 30;
  assert(equipSkin(r, engine, 5) && engine.pet.fish == 0 && r.skinOwned == 127);
  for (uint8_t skin = 0; skin < 7; ++skin) {
    assert(equipSkin(r, engine, skin));
    const uint8_t encoded = encodePetStage(3, r.skinEquipped);
    assert(petStageOf(encoded) == 3 && petSkinOf(encoded) == skin);
    assert(&petPalette(encoded) == &PET_PALETTES[skin]);
  }
  assert(petPalette(encodePetStage(2, 5)).eye == 0xFEA8);

  for (uint16_t day = 1; day <= 7; ++day) {
    assert(rollDay(r, day));
    assert(checkGift(r, 99, 60) == (day < 7 ? NO_GIFT : GIFT_SHARD));
    assert(checkGift(r, 0, 0) == NO_GIFT);
  }
  assert(r.giftPity == 0);
  assert(rollDay(r, 8) && checkGift(r, 9, 49) == GIFT_FISH);
  assert(rollDay(r, 9) && checkGift(r, 0, 80) == GIFT_WORDS);
}

std::array<uint8_t, DayLogRing::FILE_BYTES> persistedLogs;
unsigned writes = 0;

bool persistLogs(const uint8_t* bytes, size_t size) {
  ++writes;
  assert(size == persistedLogs.size());
  std::memcpy(persistedLogs.data(), bytes, size);
  return true;
}

void testBackups() {
  WordPetEngine engine;
  engine.reset(988);
  GameplaySaveV3 v3;
  GameplaySaveV35 v35;
  GrowthSaveV36 growth;
  RewardSaveV37 r;
  DayLogRing logs;
  std::array<uint8_t, DayLogRing::FILE_BYTES> archive{};
  size_t used = 0;
  for (uint16_t day = 1; day <= DayLogRing::FILE_CAPACITY; ++day) {
    assert(DayLogRing::appendToBuffer(archive.data(), archive.size(), used, {day, 0, 2, 1, 1, 1}));
  }
  assert(logs.loadBuffer(archive.data(), used));
  r.day = 32;
  assert((RewardSaveV37{}.flags & LIGHT_TOUCH_OFF) == 0);
  r.flags = BACKFILLED | LIGHT_TOUCH_OFF;
  r.badgeBits = 0x0124;
  r.boxesPending = 20;
  r.skinOwned = 0x41;
  r.skinEquipped = 6;
  std::array<uint8_t, 8448> buffer{};
  WordPetEngine restored;
  GameplaySaveV3 restoredV3;
  GameplaySaveV35 restoredV35;
  GrowthSaveV36 restoredGrowth;
  RewardSaveV37 restoredRewards;
  DayLogRing restoredLogs;
  const uint32_t crc = 0x8CD080DBu;
  for (unsigned version = 1; version <= 3; ++version) {
    const size_t bytes = wp_backup::serializeBackup(engine, v3, logs, crc, buffer.data(), buffer.size(),
                                                     version >= 2 ? &v35 : nullptr, &growth,
                                                     version == 3 ? &r : nullptr, {archive.data(), 365});
    assert(bytes == wp_backup::backupSize(988, 365, version >= 2, version == 3));
    assert(bytes <= 8448 && buffer[3] == '0' + version);
    bool hasExtension = false;
    restoredRewards.badgeBits = 0xAAAA;
    assert(wp_backup::deserializeBackup(buffer.data(), bytes, 988, crc, restored, restoredV3,
                                       restoredLogs, &restoredV35, &restoredGrowth, &hasExtension,
                                       &restoredRewards, persistLogs));
    assert(writes == version && persistedLogs == archive);
    const auto* archiveBlock = buffer.data() + wp_backup::backupSize(988, 0);
    assert(std::memcmp(archiveBlock, archive.data(), archive.size()) == 0);
    DayLogEntry entry{};
    assert(restoredLogs.size() == 30 && restoredLogs.get(29, entry) && entry.studyDay == 365);
    assert(hasExtension == (version >= 2));
    if (version < 3) assert(restoredRewards.badgeBits == 0xAAAA);
    else assert(std::memcmp(&restoredRewards, &r, sizeof(r)) == 0 && bytes == 8224);
  }
  const size_t bytes = wp_backup::backupSize(988, 365, true, true);
  buffer[bytes - sizeof(r) + offsetof(RewardSaveV37, skinEquipped)] = 7;
  wp_storage_detail::writeLe32(buffer.data() + 16, wpCrc32(buffer.data() + 20, bytes - 20));
  assert(!wp_backup::deserializeBackup(buffer.data(), bytes, 988, crc, restored, restoredV3,
                                       restoredLogs, nullptr, nullptr, nullptr, &restoredRewards, persistLogs));
  assert(writes == 3);
  assert(std::memcmp(&restoredRewards, &r, sizeof(r)) == 0);
  assert(wp_backup::backupSize(1000, 365, true, true) <= 8448);
}

} // namespace

int main() {
  testAssets();
  testInputLatch();
  testLightSamples();
  testBands();
  testExpedition();
  testBoxes();
  testSnacks();
  testBadgesSkinsAndGift();
  testBackups();
  std::puts("PASS: v3.7 assets, input, light samples, dirty rows, rewards, and WPB3 compatibility");
}
