#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

#include "backup_v3.h"
#include "csv_escape.h"
#include "duel_score.h"
#include "summary_flow.h"

static bool archiveReplaced = false;

static bool replaceArchive(const uint8_t*, size_t) {
  archiveReplaced = true;
  return true;
}

static void testBackupPreflight() {
  constexpr uint32_t packCrc = 0x01020304;
  WordPetEngine source;
  source.reset(3);
  GameplaySaveV35 v35;
  GrowthSaveV36 growth;
  RewardSaveV37 rewards;
  std::vector<uint8_t> input(wp_backup::backupSize(3, 0, true, true));
  assert(wp_backup::serializeBackup(source, {}, {}, packCrc, input.data(), input.size(),
                                    &v35, &growth, &rewards) == input.size());

  uint32_t inspectedCrc = 0;
  uint16_t inspectedCount = 0;
  assert(wp_backup::inspectHeader(input.data(), input.size(), inspectedCrc, inspectedCount));
  assert(inspectedCrc == packCrc && inspectedCount == 3);
  assert(!wp_backup::inspectHeader(input.data(), input.size() - 1, inspectedCrc, inspectedCount));

  WordPetEngine target;
  target.reset(2);
  target.words[1].dueDay = 41;
  target.pet.fish = 79;
  target.firstTodayBits[0] = 2;
  GameplaySaveV3 targetV3;
  targetV3.bossWins = 7;
  DayLogRing targetLogs;
  targetLogs.append({42, 1796186400u, 8, 7, 2, 4});
  v35.dailyMiniFish = 3;
  growth.gp = 759;
  rewards.flags = wp_rewards::CAKE_BUFF_PENDING;
  const size_t targetSize = wp_backup::backupSize(2, 1, true, true);
  std::vector<uint8_t> before(targetSize), after(targetSize);
  assert(wp_backup::serializeBackup(target, targetV3, targetLogs, packCrc, before.data(), before.size(),
                                    &v35, &growth, &rewards) == targetSize);
  bool hasExtension = false;
  const auto restore = [&] {
    return wp_backup::deserializeBackup(input.data(), input.size(), 2, packCrc,
                                        target, targetV3, targetLogs, &v35, &growth, &hasExtension,
                                        &rewards, replaceArchive);
  };
  assert(!restore());
  input[input.size() - wp_backup::REWARD_EXTENSION_BYTES] = 0;
  wp_storage_detail::writeLe32(input.data() + 16,
      wpCrc32(input.data() + wp_backup::HEADER_BYTES, input.size() - wp_backup::HEADER_BYTES));
  assert(!wp_backup::inspectHeader(input.data(), input.size(), inspectedCrc, inspectedCount));
  assert(!restore() && !archiveReplaced && !hasExtension);
  assert(wp_backup::serializeBackup(target, targetV3, targetLogs, packCrc, after.data(), after.size(),
                                    &v35, &growth, &rewards) == targetSize);
  assert(before == after);
}

static void testSnapshotFileMatching() {
  using namespace wp_storage_detail;
  constexpr uint32_t packCrc = 0x0708090A;
  struct FixtureSnapshot {
    uint32_t generation;
    uint32_t packCrc;
    uint32_t wordCrc;
    uint16_t count;
    CfgSaveV2 cfg;
  };
  std::array<uint8_t, wordStateFileSize(1)> primary{}, backup{};
  WordState word{};
  word.box = 2;
  assert(serializeWordStates(&word, 1, packCrc, backup.data(), backup.size()) == backup.size());
  word.box = 5;
  assert(serializeWordStates(&word, 1, packCrc, primary.data(), primary.size()) == primary.size());
  FixtureSnapshot slots[2] = {{2, packCrc, wordDataCrc(backup.data()), 1, {}},
                              {3, packCrc, wordDataCrc(primary.data()), 1, {}}};
  slots[0].cfg.activePack = slots[1].cfg.activePack = 1;
  const uint8_t* matchedFile = nullptr;
  const auto match = [&](uint32_t crc) {
    for (const auto* candidate : {&primary, &backup}) {
      if (validateWordStateFile(candidate->data(), candidate->size(), 1, packCrc, &crc)) {
        matchedFile = candidate->data();
        return true;
      }
    }
    return false;
  };
  assert(findMatchingSnapshot(slots, 1, 1, packCrc, match) == &slots[1] && matchedFile == primary.data());
  primary.swap(backup);
  assert(findMatchingSnapshot(slots, 1, 1, packCrc, match) == &slots[1] && matchedFile == backup.data());
  // Simulate an interrupted publish: both files have valid self-checks, but only the older
  // snapshot has its matching word CRC and it lives in the backup file.
  primary.swap(backup);
  word.box = 7;
  assert(serializeWordStates(&word, 1, packCrc, primary.data(), primary.size()) == primary.size());
  assert(findMatchingSnapshot(slots, 1, 1, packCrc, match) == &slots[0] && matchedFile == backup.data());
  assert(!findMatchingSnapshot(slots, 2, 1, packCrc, match));
  assert(!findMatchingSnapshot(slots, 1, 2, packCrc, match));
  assert(!findMatchingSnapshot(slots, 1, 1, packCrc ^ 1u, match));
  backup.back() ^= 1;
  assert(!findMatchingSnapshot(slots, 1, 1, packCrc, match));
}

static void testCsvEscape() {
  assert(formatCsvField(nullptr).empty());
  assert(formatCsvField("plain") == "plain");
  assert(formatCsvField("a,b") == "\"a,b\"");
  assert(formatCsvField("a\"b") == "\"a\"\"b\"");
  assert(formatCsvField("a\rb") == "\"a\rb\"");
  assert(formatCsvField(u8"中文,\"引号\"\r\n次行") == u8"\"中文,\"\"引号\"\"\r\n次行\"");
}

static void testDuelScore() {
  using namespace wp_duel;
  RoundScore local, peer;
  local.send(910, 500);
  assert(!local.retryDue(749) && local.retryDue(750));
  local.acknowledge(911);
  assert(!local.localAcked && local.retryDue(1000));
  assert(local.retryDue(1250) && !local.retryDue(1500));
  assert(!peer.receive(ANSWER_MS));
  assert(peer.receive(910) && peer.receive(910) && !peer.receive(911));
  local.acknowledge(910);
  assert(local.status(2000, 2000, 2000) == WAITING);

  peer.send(NO_SCORE, ANSWER_MS);
  assert(local.receive(NO_SCORE));
  assert(peer.status(8849, 8700, 8849) == WAITING);
  peer.acknowledge(NO_SCORE);
  assert(peer.status(8850, 8750, 8850) == CONFIRMED);
  assert(local.status(8850, 8750, 8850) == CONFIRMED && !local.retryDue(8850));
  assert(local.localAnswer == peer.peerAnswer && local.peerAnswer == peer.localAnswer);

  RoundScore disconnected;
  disconnected.send(300, 300);
  assert(disconnected.status(8300, 300, 8300) == WAITING);
  assert(disconnected.status(8301, 300, 8301) == INTERRUPTED);
  assert(disconnected.status(16001, 16001, 16001) == INTERRUPTED);
  assert(!peerTimedOut(10, 11));
  assert(peerTimedOut(8000, UINT32_MAX));
}

static void testReinforcePreservesSnack() {
  SummaryActionState actions;
  actions.canReinforce = true;
  assert(actions.continueKind() == CONT_DAILY_REINFORCE);
  RewardSaveV37 rewards;
  GrowthSaveV36 growth;
  WordPetEngine engine;
  engine.reset(2);
  rewards.flags = wp_rewards::MILK_SHIELD_PENDING | wp_rewards::CAKE_BUFF_PENDING;
  growth.snackCombo = 3;
  if (summaryConsumesSnackBuff(actions.continueKind())) wp_rewards::consumeSnack(rewards, growth, engine);
  assert(growth.snackCombo == 3);
  assert(rewards.flags == (wp_rewards::MILK_SHIELD_PENDING | wp_rewards::CAKE_BUFF_PENDING));
  actions.remainingDaily = 1;
  assert(actions.continueKind() == CONT_DAILY_REMAINING && summaryConsumesSnackBuff(actions.continueKind()));
  const auto buff = wp_rewards::consumeSnack(rewards, growth, engine);
  assert(buff.milk && buff.cake && growth.snackCombo == 0);
}

int main() {
  testBackupPreflight();
  testSnapshotFileMatching();
  testCsvEscape();
  testDuelScore();
  testReinforcePreservesSnack();
  std::puts("PASS: v3.8 backup preflight, snapshot pairing, CSV fields, duel ACKs, and snack preservation");
}
