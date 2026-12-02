#include <cassert>
#include <cstdio>
#include <vector>

#include "backup_v3.h"

static_assert(sizeof(PetSaveV2) == 12 && offsetof(PetSaveV2, fish) == 6);
static_assert(sizeof(DaySaveV2) == 20 && offsetof(DaySaveV2, lastSyncEpoch) == 8);
static_assert(sizeof(StatSaveV2) == 12 && sizeof(CfgSaveV2) == 4 && sizeof(WordState) == 4);
static_assert(sizeof(GameplaySaveV3) == 148 && offsetof(GameplaySaveV3, tamedBits) == 20);

static void testV35Codec() {
  GameplayV3 src;
  src.v35.lightCalibrated = 1;
  src.v35.lightBrightAdc = 0x123;
  src.v35.lightDarkAdc = 0xABC;
  src.v35.streakDays = 0x1234;
  src.v35.bestStreak = 0x5678;
  src.v35.streakShields = 2;
  src.v35.dailyMiniFish = 5;
  src.v35.lastAdvanceCalDay = 0x11223344;
  src.v35.slotBox2[0] = 0x201;
  src.v35.slotBox4[1] = 0x302;
  src.v35.slotBox5[3] = 0x403;
  src.v35.bestSprintScore = 0x543;
  src.v35.bestSyllableCleared = 0x654;
  src.v35.lastStreakDay = 0x765;
  src.v35.offlineDayAdvanced = 1;
  src.v35.lastStreakCalDay = 0x01020304;

  uint8_t bytes[GameplayV3::V35_SAVE_BYTES]{};
  src.encodeV35(bytes);
  const uint8_t expected[] = {
    1, 1, 0x23, 0x01, 0xBC, 0x0A, 0x34, 0x12, 0x78, 0x56, 2, 5, 0x44, 0x33, 0x22, 0x11,
    1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 4,
    0x43, 5, 0x54, 6, 0x65, 7, 1, 4, 3, 2, 1
  };
  static_assert(sizeof(expected) == sizeof(bytes));
  assert(std::memcmp(bytes, expected, sizeof(bytes)) == 0);
  GameplayV3 dst;
  assert(dst.v35.lightBrightAdc == 2000 && dst.v35.dailyMiniFish == 0);
  assert(!dst.decodeV35(bytes, sizeof(bytes) - 1));
  assert(dst.decodeV35(expected, sizeof(expected)));
  assert(dst.v35.slotBox5[3] == 0x403 && dst.v35.lastStreakCalDay == 0x01020304);
  dst.encodeV35(bytes);
  assert(std::memcmp(bytes, expected, sizeof(bytes)) == 0);
  bytes[11] = 10;
  assert(dst.decodeV35(bytes, sizeof(bytes)) && dst.v35.dailyMiniFish == 5);
  bytes[0] = 2;
  assert(!dst.decodeV35(bytes, sizeof(bytes)) && dst.v35.ver == 1);
}

int main() {
  testV35Codec();
  WordPetEngine src;
  src.reset(600);
  src.cfg.newPerDay = 5;
  src.pet.stage = 2;
  src.pet.branch = BRANCH_FLASH;
  src.pet.hunger = 64;
  src.pet.mood = 92;
  src.pet.fish = 128;
  src.pet.lv = 9;
  src.pet.exp = 33;
  src.day.studyDay = 12;
  src.day.totalDays = 14;
  src.day.goldenLeft = 1;
  src.day.lastSyncEpoch = 1796100000u;
  src.stat.answered = 210;
  src.stat.correct = 191;
  src.stat.bestCombo = 19;
  src.words[5].box = 4;
  src.words[5].lapses = 2;
  src.words[5].dueDay = 19;
  src.words[5].hist = 0x5B;
  src.words[599].box = 6;
  src.words[599].dueDay = 42;

  GameplaySaveV3 srcV3{};
  srcV3.decoOwned = DECO_BOOKSHELF | DECO_FISHTANK;
  srcV3.decoEquipped = DECO_FISHTANK;
  srcV3.bossWins = 2;
  srcV3.lastBossDay = 7;
  srcV3.totalAnswerMs = 42000;
  srcV3.timedAnswers = 20;
  srcV3.tamedBits[5 / 8] |= (1u << (5 % 8));

  DayLogRing srcLogs;
  srcLogs.append({11, 1796000000u, 15, 14, 5, 9});
  srcLogs.append({12, 1796100000u, 12, 11, 4, 8});

  const uint32_t packCrc = 0xAABBCCDDu;
  const size_t need = wp_backup::backupSize(src.vocabCount, static_cast<uint16_t>(srcLogs.size()));
  std::vector<uint8_t> buf(need);
  const size_t written = wp_backup::serializeBackup(src, srcV3, srcLogs, packCrc, buf.data(), buf.size());
  assert(written == need);
  // Frozen size and payload CRC from the same fixture built with pre-v3.5 sources.
  assert(written == 2888 && std::memcmp(buf.data(), "WPB1", 4) == 0);
  assert(wp_storage_detail::readLe32(buf.data() + 16) == 0x8BD3B3B7u);

  // Valid round-trip restore
  WordPetEngine dst;
  dst.reset(600);
  GameplaySaveV3 dstV3{};
  DayLogRing dstLogs;
  assert(wp_backup::deserializeBackup(buf.data(), buf.size(), 600, packCrc, dst, dstV3, dstLogs));
  assert(dst.pet.fish == 128 && dst.pet.stage == 2 && dst.pet.branch == BRANCH_FLASH);
  assert(dst.day.studyDay == 12 && dst.day.lastSyncEpoch == 1796100000u);
  assert(dst.cfg.newPerDay == 5);
  assert(dst.words[5].box == 4 && dst.words[5].lapses == 2 && dst.words[5].dueDay == 19 && dst.words[5].hist == 0x5B);
  assert(dst.words[599].box == 6 && dst.words[599].dueDay == 42);
  assert(dstV3.decoOwned == (DECO_BOOKSHELF | DECO_FISHTANK) && dstV3.decoEquipped == DECO_FISHTANK);
  assert(dstV3.bossWins == 2 && (dstV3.tamedBits[0] & (1u << 5)));
  assert(dstLogs.size() == 2);
  DayLogEntry e{};
  assert(dstLogs.get(1, e) && e.studyDay == 12 && e.correct == 11);

  GrowthSaveV36 growth, restoredGrowth;
  GameplaySaveV35 v35, restoredV35;
  bool hasExtension = true;
  restoredGrowth.gp = 999;
  assert(wp_backup::deserializeBackup(buf.data(), buf.size(), 600, packCrc, dst, dstV3, dstLogs,
                                      &restoredV35, &restoredGrowth, &hasExtension));
  assert(!hasExtension && restoredGrowth.gp == 0 && !(restoredGrowth.flags & wp_growth::MIGRATED));

  v35.lightCalibrated = 1;
  v35.streakShields = 2;
  v35.dailyMiniFish = 3;
  v35.slotBox5[3] = 0x123;
  growth.flags = wp_growth::MIGRATED;
  growth.gp = 42987;
  growth.companionDays = 73;
  growth.lastCompanionDay = 12;
  wp_growth::rollQuests(growth, 12, v35.streakShields);
  growth.questBits = 3;
  growth.questProg[0] = 1;
  growth.accessoryOwned = 0x5FF;
  growth.equipped[0] = 2;
  growth.equipped[1] = 7;
  growth.plaqueLevel = 400000;
  growth.plaquePaid = 6178;
  growth.shinyAnnounced = 376;
  growth.legendaryAnnounced = 59;
  growth.starBits = 0x65C;
  growth.fishVault = 9987;
  growth.fishToday = 19;
  growth.perfectStreak = 7;
  growth.bestPerfectStreak = 9;
  growth.festivalCalDay = 21874;
  growth.reserved[7] = 0xA9;
  std::vector<uint8_t> extended(need + wp_backup::EXTENSION_BYTES);
  assert(wp_backup::serializeBackup(src, srcV3, srcLogs, packCrc, extended.data(), extended.size() - 1,
                                    &v35, &growth) == 0);
  assert(wp_backup::serializeBackup(src, srcV3, srcLogs, packCrc, extended.data(), extended.size(),
                                    &v35, &growth) == extended.size());
  assert(std::memcmp(extended.data(), "WPB2", 4) == 0);
  assert(std::memcmp(extended.data() + wp_backup::HEADER_BYTES, buf.data() + wp_backup::HEADER_BYTES,
                     need - wp_backup::HEADER_BYTES) == 0);
  assert(wp_backup::deserializeBackup(extended.data(), extended.size(), 600, packCrc, dst, dstV3, dstLogs,
                                      &restoredV35, &restoredGrowth, &hasExtension));
  assert(hasExtension && dst.pet.fish == src.pet.fish && dstLogs.size() == srcLogs.size());
  assert(std::memcmp(&v35, &restoredV35, sizeof(v35)) == 0);
  assert(std::memcmp(&growth, &restoredGrowth, sizeof(growth)) == 0);

  // A different book must leave the entire target save intact, including its word states and logs.
  dst.words[5].hist = 0xA4;
  dstLogs.append({13, 1796186400u, 8, 7, 2, 4});
  const uint32_t otherCrc = packCrc ^ 1u;
  std::vector<uint8_t> before(wp_backup::backupSize(600, 3, true));
  std::vector<uint8_t> after(before.size());
  assert(wp_backup::serializeBackup(dst, dstV3, dstLogs, otherCrc, before.data(), before.size(),
                                    &restoredV35, &restoredGrowth) == before.size());
  assert(!wp_backup::deserializeBackup(extended.data(), extended.size(), 600, otherCrc, dst, dstV3, dstLogs,
                                       &restoredV35, &restoredGrowth, &hasExtension));
  assert(wp_backup::serializeBackup(dst, dstV3, dstLogs, otherCrc, after.data(), after.size(),
                                    &restoredV35, &restoredGrowth) == after.size());
  assert(before == after);

  // Validate the extension before touching any outputs, even with a matching payload CRC.
  extended[need] = 2;
  auto* payload = extended.data() + wp_backup::HEADER_BYTES;
  wp_storage_detail::writeLe32(extended.data() + 16, wpCrc32(payload, extended.size() - wp_backup::HEADER_BYTES));
  dst.pet.fish = 42;
  assert(!wp_backup::deserializeBackup(extended.data(), extended.size(), 600, packCrc, dst, dstV3, dstLogs,
                                       &restoredV35, &restoredGrowth, &hasExtension));
  assert(dst.pet.fish == 42 && restoredGrowth.gp == growth.gp);

  // Corruption rejection (flip 1 bit in payload)
  buf[buf.size() - 5] ^= 0x01;
  WordPetEngine untouched;
  untouched.reset(600);
  untouched.pet.fish = 77;
  assert(!wp_backup::deserializeBackup(buf.data(), buf.size(), 600, packCrc, untouched, dstV3, dstLogs));
  assert(untouched.pet.fish == 77);

  std::printf("PASS: legacy WPB1 (%zu bytes), WPB2 round-trip, corruption rejection and v35 codec\n", written);
  return 0;
}
