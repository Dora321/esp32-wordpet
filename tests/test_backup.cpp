#include <cassert>
#include <cstdio>
#include <vector>

#include "backup_v3.h"

int main() {
  WordPetEngine src;
  src.reset(600);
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

  // Valid round-trip restore
  WordPetEngine dst;
  dst.reset(600);
  GameplaySaveV3 dstV3{};
  DayLogRing dstLogs;
  assert(wp_backup::deserializeBackup(buf.data(), buf.size(), 600, packCrc, dst, dstV3, dstLogs));
  assert(dst.pet.fish == 128 && dst.pet.stage == 2 && dst.pet.branch == BRANCH_FLASH);
  assert(dst.day.studyDay == 12 && dst.day.lastSyncEpoch == 1796100000u);
  assert(dst.words[5].box == 4 && dst.words[5].lapses == 2 && dst.words[5].dueDay == 19 && dst.words[5].hist == 0x5B);
  assert(dst.words[599].box == 6 && dst.words[599].dueDay == 42);
  assert(dstV3.decoOwned == (DECO_BOOKSHELF | DECO_FISHTANK) && dstV3.decoEquipped == DECO_FISHTANK);
  assert(dstV3.bossWins == 2 && (dstV3.tamedBits[0] & (1u << 5)));
  assert(dstLogs.size() == 2);
  DayLogEntry e{};
  assert(dstLogs.get(1, e) && e.studyDay == 12 && e.correct == 11);

  // Corruption rejection (flip 1 bit in payload)
  buf[buf.size() - 5] ^= 0x01;
  WordPetEngine untouched;
  untouched.reset(600);
  untouched.pet.fish = 77;
  assert(!wp_backup::deserializeBackup(buf.data(), buf.size(), 600, packCrc, untouched, dstV3, dstLogs));
  assert(untouched.pet.fish == 77);

  std::printf("PASS: backup_v3 round-trip (%zu bytes) & corruption rejection\n", written);
  return 0;
}
