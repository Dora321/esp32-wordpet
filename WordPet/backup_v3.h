#pragma once

#include "gameplay_v3.h"
#include "rewards_v37.h"

#include <cstring>

// Compact, endian-safe, CRC32-verified full device backup format ("WPB1").
// Captures 100% of PetSaveV2 + DaySaveV2 + StatSaveV2 + CfgSaveV2 + GameplaySaveV3 +
// daily bitmaps + WordState[wordCount] + up to 365 DayLogEntry records.
// WPB2 appends the packed v35 and g35 saves. WPB3 adds a versioned r37 block.
namespace wp_backup {

static constexpr size_t HEADER_BYTES = 20;
static constexpr size_t FIXED_PAYLOAD_BYTES =
    11 + 17 + 12 + 4 + (18 + WordPetEngine::BITMAP_BYTES) +
    (WordPetEngine::BITMAP_BYTES * 2 + 2);  // = 448 bytes

static constexpr uint8_t EXTENSION_VER = 1;
static constexpr size_t EXTENSION_HEADER_BYTES = 3;
static constexpr size_t EXTENSION_BYTES = EXTENSION_HEADER_BYTES + sizeof(GameplaySaveV35) + sizeof(GrowthSaveV36);
static constexpr uint8_t REWARD_EXTENSION_VER = 2;
static constexpr size_t REWARD_EXTENSION_BYTES = EXTENSION_HEADER_BYTES + sizeof(RewardSaveV37);
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "WPB2 packed saves require little endian");

inline size_t backupSize(uint16_t wordCount, uint16_t logCount, bool extended = false, bool rewards = false) {
  return HEADER_BYTES + FIXED_PAYLOAD_BYTES +
         static_cast<size_t>(wordCount) * sizeof(WordState) +
         static_cast<size_t>(logCount) * sizeof(DayLogEntry) + (extended ? EXTENSION_BYTES : 0) +
         (extended && rewards ? REWARD_EXTENSION_BYTES : 0);
}

struct LogArchive {
  const uint8_t* bytes = nullptr;
  uint16_t count = 0;
};

inline size_t serializeBackup(const WordPetEngine& engine, const GameplaySaveV3& v3,
                              const DayLogRing& logs, uint32_t packCrc,
                              uint8_t* out, size_t capacity, const GameplaySaveV35* v35 = nullptr,
                              const GrowthSaveV36* growth = nullptr,
                              const RewardSaveV37* rewards = nullptr, LogArchive archive = {}) {
  using namespace wp_storage_detail;
  const uint16_t wordCount = engine.vocabCount;
  const uint16_t logCount = archive.bytes ? archive.count : static_cast<uint16_t>(logs.size());
  const bool extended = v35 && growth;
  const bool rewardExtension = extended && rewards;
  const size_t total = backupSize(wordCount, logCount, extended, rewardExtension);
  if (!out || capacity < total || wordCount > WP_MAX_WORDS || logCount > DayLogRing::FILE_CAPACITY) return 0;

  uint8_t* p = out + HEADER_BYTES;
  // 1. PetSaveV2 (11B)
  *p++ = engine.pet.stage;
  *p++ = engine.pet.branch;
  *p++ = engine.pet.hunger;
  *p++ = engine.pet.mood;
  *p++ = engine.pet.flags;
  writeLe16(p, engine.pet.fish); p += 2;
  writeLe16(p, engine.pet.lv);   p += 2;
  writeLe16(p, engine.pet.exp);  p += 2;

  // 2. DaySaveV2 (17B)
  writeLe16(p, engine.day.studyDay);            p += 2;
  writeLe16(p, engine.day.totalDays);           p += 2;
  *p++ = engine.day.expToday;
  *p++ = engine.day.goldenLeft;
  *p++ = engine.day.dayFlags;
  writeLe32(p, engine.day.lastSyncEpoch);       p += 4;
  writeLe16(p, static_cast<uint16_t>(engine.day.tzMin)); p += 2;
  writeLe32(p, engine.day.uptimeSinceAdvanceS); p += 4;

  // 3. StatSaveV2 (12B)
  writeLe32(p, engine.stat.answered);           p += 4;
  writeLe32(p, engine.stat.correct);            p += 4;
  writeLe16(p, engine.stat.bestCombo);          p += 2;
  writeLe16(p, engine.stat.monstersDefeated);   p += 2;

  // 4. CfgSaveV2 (4B)
  *p++ = engine.cfg.sound;
  *p++ = engine.cfg.volume;
  *p++ = engine.cfg.activePack;
  *p++ = engine.cfg.newPerDay;

  // 5. GameplaySaveV3 (18 + BITMAP_BYTES)
  *p++ = v3.decoOwned;
  *p++ = v3.decoEquipped;
  *p++ = v3.chestsOpened;
  *p++ = v3.bossWins;
  writeLe16(p, v3.lastBossDay);                 p += 2;
  writeLe32(p, v3.totalAnswerMs);               p += 4;
  writeLe32(p, v3.timedAnswers);                p += 4;
  writeLe32(p, v3.lastSeenEpoch);               p += 4;
  std::memcpy(p, v3.tamedBits, sizeof(v3.tamedBits)); p += sizeof(v3.tamedBits);

  // 6. Engine daily bitmaps (2*BITMAP_BYTES + 2)
  std::memcpy(p, engine.firstTodayBits, sizeof(engine.firstTodayBits));       p += sizeof(engine.firstTodayBits);
  std::memcpy(p, engine.queuedForQuizBits, sizeof(engine.queuedForQuizBits)); p += sizeof(engine.queuedForQuizBits);
  *p++ = engine.newStudiedToday;
  *p++ = engine.earlyCorrectCounter;

  // 7. WordState[wordCount]
  for (uint16_t i = 0; i < wordCount; ++i) {
    writeLe16(p, engine.words[i].dueDay); p += 2;
    *p++ = static_cast<uint8_t>(engine.words[i].box | (engine.words[i].lapses << 3));
    *p++ = engine.words[i].hist;
  }

  // 8. DayLogEntry[logCount]
  if (archive.bytes) {
    const size_t logBytes = logCount * DayLogRing::RECORD_BYTES;
    if (archive.bytes != p) std::memmove(p, archive.bytes, logBytes);
    p += logBytes;
  } else {
    DayLogEntry e{};
    for (uint16_t i = 0; i < logCount; ++i) {
      logs.get(i, e);
      writeLe16(p, e.studyDay); p += 2;
      writeLe32(p, e.epoch);    p += 4;
      *p++ = e.answered;
      *p++ = e.correct;
      *p++ = e.newLearned;
      *p++ = e.promoted;
    }
  }

  if (extended) {
    *p++ = EXTENSION_VER;
    writeLe16(p, EXTENSION_BYTES - EXTENSION_HEADER_BYTES);
    p += 2;
    std::memcpy(p, v35, sizeof(*v35));
    std::memcpy(p + sizeof(*v35), growth, sizeof(*growth));
    p += sizeof(*v35) + sizeof(*growth);
  }
  if (rewardExtension) {
    *p++ = REWARD_EXTENSION_VER;
    writeLe16(p, sizeof(*rewards));
    std::memcpy(p + 2, rewards, sizeof(*rewards));
  }

  const uint32_t payloadLen = static_cast<uint32_t>(total - HEADER_BYTES);
  const uint32_t payloadCrc = wpCrc32(out + HEADER_BYTES, payloadLen);
  std::memcpy(out, rewardExtension ? "WPB3" : extended ? "WPB2" : "WPB1", 4);
  writeLe16(out + 4, wordCount);
  writeLe32(out + 6, packCrc);
  writeLe16(out + 10, logCount);
  writeLe32(out + 12, payloadLen);
  writeLe32(out + 16, payloadCrc);
  return total;
}

inline bool inspectHeader(const uint8_t* data, size_t size,
                          uint32_t& outPackCrc, uint16_t& outWordCount) {
  using namespace wp_storage_detail;
  if (!data || size < HEADER_BYTES + FIXED_PAYLOAD_BYTES) return false;
  const bool rewardExtension = std::memcmp(data, "WPB3", 4) == 0;
  const bool extended = rewardExtension || std::memcmp(data, "WPB2", 4) == 0;
  if (!extended && std::memcmp(data, "WPB1", 4) != 0) return false;
  const uint16_t wordCount = readLe16(data + 4);
  const uint32_t packCrc = readLe32(data + 6);
  const uint16_t logCount = readLe16(data + 10);
  const uint32_t payloadLen = readLe32(data + 12);
  const uint32_t payloadCrc = readLe32(data + 16);

  if (wordCount == 0 || wordCount > WP_MAX_WORDS || logCount > DayLogRing::FILE_CAPACITY) return false;
  if (size != backupSize(wordCount, logCount, extended, rewardExtension) || payloadLen != size - HEADER_BYTES) return false;
  if (wpCrc32(data + HEADER_BYTES, payloadLen) != payloadCrc) return false;

  RewardSaveV37 restoredRewards;
  const uint8_t* rewardBlock = data + size - (rewardExtension ? REWARD_EXTENSION_BYTES : 0);
  if (rewardExtension) {
    if (rewardBlock[0] != REWARD_EXTENSION_VER || readLe16(rewardBlock + 1) != sizeof(restoredRewards)) return false;
    std::memcpy(&restoredRewards, rewardBlock + EXTENSION_HEADER_BYTES, sizeof(restoredRewards));
    if (!wp_rewards::validSave(restoredRewards)) return false;
  }
  GrowthSaveV36 restoredGrowth;
  if (extended) {
    const uint8_t* ext = rewardBlock - EXTENSION_BYTES;
    if (ext[0] != EXTENSION_VER || readLe16(ext + 1) != EXTENSION_BYTES - EXTENSION_HEADER_BYTES) return false;
    const uint8_t* v35Block = ext + EXTENSION_HEADER_BYTES;
    std::memcpy(&restoredGrowth, v35Block + sizeof(GameplaySaveV35), sizeof(restoredGrowth));
    if (v35Block[0] != 1 || !wp_growth::validSave(restoredGrowth)) return false;
  }
  outPackCrc = packCrc;
  outWordCount = wordCount;
  return true;
}

inline bool deserializeBackup(const uint8_t* data, size_t size,
                              uint16_t currentWordCount, uint32_t currentPackCrc,
                              WordPetEngine& engine, GameplaySaveV3& v3, DayLogRing& logs,
                              GameplaySaveV35* v35 = nullptr, GrowthSaveV36* growth = nullptr,
                              bool* hasExtension = nullptr, RewardSaveV37* rewards = nullptr,
                              bool (*persistLogs)(const uint8_t*, size_t) = nullptr) {
  using namespace wp_storage_detail;
  uint32_t packCrc;
  uint16_t wordCount;
  if (!inspectHeader(data, size, packCrc, wordCount) ||
      packCrc != currentPackCrc || wordCount != currentWordCount) return false;
  const bool rewardExtension = data[3] == '3';
  const bool extended = data[3] != '1';
  const uint16_t logCount = readLe16(data + 10);
  const uint8_t* logBlock = data + backupSize(wordCount, 0);
  const size_t logBytes = logCount * DayLogRing::RECORD_BYTES;
  if (persistLogs && !persistLogs(logBlock, logBytes)) return false;
  if (extended) {
    const uint8_t* v35Block = data + size - (rewardExtension ? REWARD_EXTENSION_BYTES : 0) -
                             EXTENSION_BYTES + EXTENSION_HEADER_BYTES;
    if (v35) std::memcpy(v35, v35Block, sizeof(*v35));
    if (growth) std::memcpy(growth, v35Block + sizeof(GameplaySaveV35), sizeof(*growth));
  } else if (growth) {
    *growth = GrowthSaveV36{};
  }
  if (hasExtension) *hasExtension = extended;
  if (rewardExtension && rewards) std::memcpy(rewards, data + size - sizeof(*rewards), sizeof(*rewards));

  // All header + full payload CRC32 checks passed above; apply directly in-place
  // (avoids allocating a ~15KB WordPetEngine temporary on ESP32's 8KB loopTask stack!).
  const uint8_t* p = data + HEADER_BYTES;
  engine.reset(currentWordCount);

  // 1. PetSaveV2
  engine.pet.stage  = *p++;
  engine.pet.branch = *p++;
  engine.pet.hunger = *p++;
  engine.pet.mood   = *p++;
  engine.pet.flags  = *p++;
  engine.pet.fish   = readLe16(p); p += 2;
  engine.pet.lv     = readLe16(p); p += 2;
  engine.pet.exp    = readLe16(p); p += 2;

  // 2. DaySaveV2
  engine.day.studyDay            = readLe16(p); p += 2;
  engine.day.totalDays           = readLe16(p); p += 2;
  engine.day.expToday            = *p++;
  engine.day.goldenLeft          = *p++;
  engine.day.dayFlags            = *p++;
  engine.day.lastSyncEpoch       = readLe32(p); p += 4;
  engine.day.tzMin               = static_cast<int16_t>(readLe16(p)); p += 2;
  engine.day.uptimeSinceAdvanceS = readLe32(p); p += 4;

  // 3. StatSaveV2
  engine.stat.answered         = readLe32(p); p += 4;
  engine.stat.correct          = readLe32(p); p += 4;
  engine.stat.bestCombo        = readLe16(p); p += 2;
  engine.stat.monstersDefeated = readLe16(p); p += 2;

  // 4. CfgSaveV2
  engine.cfg.sound      = *p++;
  engine.cfg.volume     = *p++;
  engine.cfg.activePack = *p++;
  engine.cfg.newPerDay  = *p++;
  if (engine.cfg.newPerDay == 0) engine.cfg.newPerDay = 5;

  // 5. GameplaySaveV3
  v3 = {};
  v3.decoOwned     = (*p++) & 0x0F;
  v3.decoEquipped  = (*p++) & v3.decoOwned;
  v3.chestsOpened  = *p++;
  v3.bossWins      = *p++;
  v3.lastBossDay   = readLe16(p); p += 2;
  v3.totalAnswerMs = readLe32(p); p += 4;
  v3.timedAnswers  = readLe32(p); p += 4;
  v3.lastSeenEpoch = readLe32(p); p += 4;
  std::memcpy(v3.tamedBits, p, sizeof(v3.tamedBits)); p += sizeof(v3.tamedBits);

  // 6. Daily bitmaps
  std::memcpy(engine.firstTodayBits, p, sizeof(engine.firstTodayBits));       p += sizeof(engine.firstTodayBits);
  std::memcpy(engine.queuedForQuizBits, p, sizeof(engine.queuedForQuizBits)); p += sizeof(engine.queuedForQuizBits);
  engine.newStudiedToday     = *p++;
  engine.earlyCorrectCounter = *p++;

  // 7. WordStates (the pack CRC and count have been verified before any mutation).
  for (uint16_t i = 0; i < wordCount; ++i) {
    const uint16_t due = readLe16(p); p += 2;
    const uint8_t bl = *p++;
    const uint8_t hist = *p++;
    engine.words[i].dueDay = due;
    engine.words[i].box    = bl & 7;
    engine.words[i].lapses = bl >> 3;
    engine.words[i].hist   = hist;
  }

  // 8. Retain the newest entries for the on-device recent view.
  return logs.loadBuffer(logBlock, logBytes);
}

}  // namespace wp_backup
