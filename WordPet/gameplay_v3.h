#pragma once

#include "storage_v2.h"

#include <string_view>

enum PetBranch : uint8_t {
  BRANCH_NONE = 0,
  BRANCH_SCHOLAR = 1,
  BRANCH_FLASH = 2,
  BRANCH_GUARDIAN = 3
};

enum DecoBit : uint8_t {
  DECO_BOOKSHELF = 1 << 0,
  DECO_CAT_TREE = 1 << 1,
  DECO_LAMP = 1 << 2,
  DECO_FISHTANK = 1 << 3
};

struct GameplaySaveV3 {
  uint8_t decoOwned = 0;
  uint8_t decoEquipped = 0;
  uint8_t chestsOpened = 0;
  uint8_t bossWins = 0;
  uint16_t lastBossDay = 0;
  uint32_t totalAnswerMs = 0;
  uint32_t timedAnswers = 0;
  uint32_t lastSeenEpoch = 0;
  uint8_t tamedBits[(WP_MAX_WORDS + 7) / 8]{};
};

struct __attribute__((packed)) GameplaySaveV35 {
  uint8_t ver = 1;
  uint8_t lightCalibrated = 0;
  uint16_t lightBrightAdc = 2000, lightDarkAdc = 400;
  uint16_t streakDays = 0, bestStreak = 0;
  uint8_t streakShields = 0;
  uint8_t dailyMiniFish = 0;
  uint32_t lastAdvanceCalDay = 0;
  uint16_t slotBox2[4]{}, slotBox4[4]{}, slotBox5[4]{};
  uint16_t bestSprintScore = 0, bestSyllableCleared = 0;
  uint16_t lastStreakDay = 0;
  uint8_t offlineDayAdvanced = 0;
  uint32_t lastStreakCalDay = 0;
};
static_assert(sizeof(GameplaySaveV35) == 51, "v35 save layout changed");

struct __attribute__((packed)) DayLogEntry {
  uint16_t studyDay;
  uint32_t epoch;
  uint8_t answered;
  uint8_t correct;
  uint8_t newLearned;
  uint8_t promoted;
};
static_assert(sizeof(DayLogEntry) == 10, "DayLogEntry must be 10 bytes");

class DayLogRing {
public:
  static constexpr std::size_t RECENT_CAPACITY = 30;
  static constexpr std::size_t FILE_CAPACITY = 365;
  static constexpr std::size_t RECORD_BYTES = sizeof(DayLogEntry);
  static constexpr std::size_t FILE_BYTES = FILE_CAPACITY * RECORD_BYTES;

  // RAM and serialized views are both indexed oldest first.
  std::size_t size() const { return size_; }

  bool get(std::size_t index, DayLogEntry& out) const {
    if (index >= size_) return false;
    out = recent_[(next_ + RECENT_CAPACITY - size_ + index) % RECENT_CAPACITY];
    return true;
  }

  void append(const DayLogEntry& entry) {
    recent_[next_] = entry;
    next_ = (next_ + 1) % RECENT_CAPACITY;
    if (size_ < RECENT_CAPACITY) ++size_;
  }

  static bool appendToBuffer(uint8_t* bytes, std::size_t capacity, std::size_t& used,
                             const DayLogEntry& entry) {
    if (!bytes || !validSize(used) || capacity < used) return false;
    if (used == FILE_BYTES) {
      std::memmove(bytes, bytes + RECORD_BYTES, FILE_BYTES - RECORD_BYTES);
      used -= RECORD_BYTES;
    }
    if (capacity - used < RECORD_BYTES) return false;
    encode(bytes + used, entry);
    used += RECORD_BYTES;
    return true;
  }

  static bool readBufferEntry(const uint8_t* bytes, std::size_t used, std::size_t index,
                              DayLogEntry& out) {
    if (!bytes || !validSize(used) || index >= used / RECORD_BYTES) return false;
    out = decode(bytes + index * RECORD_BYTES);
    return true;
  }

  bool loadBuffer(const uint8_t* bytes, std::size_t used) {
    if (!validSize(used) || (used && !bytes)) return false;
    *this = {};
    const std::size_t count = used / RECORD_BYTES;
    for (std::size_t i = count > RECENT_CAPACITY ? count - RECENT_CAPACITY : 0; i < count; ++i) {
      append(decode(bytes + i * RECORD_BYTES));
    }
    return true;
  }

#ifdef ARDUINO
  // Use after mounting LittleFS (e.g. through StorageV2::begin()).
  bool loadFromFile() {
    File file = LittleFS.open(PATH, "r");
    if (!file) {
      if (LittleFS.exists(PATH)) return false;
      *this = {};
      return true;
    }
    const std::size_t bytes = file.size();
    if (!validSize(bytes)) { file.close(); return false; }
    const std::size_t offset = bytes > RECENT_CAPACITY * RECORD_BYTES
                                  ? bytes - RECENT_CAPACITY * RECORD_BYTES : 0;
    if (offset && !file.seek(offset)) { file.close(); return false; }
    std::unique_ptr<DayLogRing> loaded(new (std::nothrow) DayLogRing());
    if (!loaded) { file.close(); return false; }
    uint8_t record[RECORD_BYTES];
    for (std::size_t i = offset; i < bytes; i += RECORD_BYTES) {
      if (file.read(record, sizeof(record)) != sizeof(record)) { file.close(); return false; }
      loaded->append(decode(record));
    }
    file.close();
    *this = *loaded;
    return true;
  }

  bool appendToFile(const DayLogEntry& entry) {
    if (!LittleFS.exists("/log") && !LittleFS.mkdir("/log")) return false;
    File source = LittleFS.open(PATH, "r");
    if (!source && LittleFS.exists(PATH)) return false;
    const std::size_t bytes = source ? source.size() : 0;
    if (!validSize(bytes)) { if (source) source.close(); return false; }
    const std::size_t skip = bytes == FILE_BYTES ? RECORD_BYTES : 0;
    if (skip && !source.seek(skip)) { source.close(); return false; }
    File temp = LittleFS.open(TEMP_PATH, "w");
    if (!temp) { if (source) source.close(); return false; }
    // Publish the whole update with one LittleFS rename, retaining the old file if a write fails.
    std::unique_ptr<DayLogRing> updated(new (std::nothrow) DayLogRing());
    if (!updated) {
      temp.close();
      if (source) source.close();
      return false;
    }
    uint8_t record[RECORD_BYTES];
    for (std::size_t i = skip; i < bytes; i += RECORD_BYTES) {
      if (source.read(record, sizeof(record)) != sizeof(record) ||
          temp.write(record, sizeof(record)) != sizeof(record)) {
        temp.close();
        if (source) source.close();
        return false;
      }
      updated->append(decode(record));
    }
    encode(record, entry);
    if (temp.write(record, sizeof(record)) != sizeof(record)) {
      temp.close();
      if (source) source.close();
      return false;
    }
    temp.flush();
    const bool writeErr = temp.getWriteError() != 0;
    temp.close();
    if (source) source.close();
    if (writeErr || !LittleFS.rename(TEMP_PATH, PATH)) return false;
    updated->append(entry);
    *this = *updated;
    return true;
  }
#endif

private:
  DayLogEntry recent_[RECENT_CAPACITY]{};
  std::size_t next_ = 0;
  std::size_t size_ = 0;

#ifdef ARDUINO
  static constexpr const char* PATH = "/log/days.bin";
  static constexpr const char* TEMP_PATH = "/log/days.tmp";
#endif

  static bool validSize(std::size_t bytes) { return bytes <= FILE_BYTES && bytes % RECORD_BYTES == 0; }

  static void encode(uint8_t* bytes, const DayLogEntry& entry) {
    wp_storage_detail::writeLe16(bytes, entry.studyDay);
    wp_storage_detail::writeLe32(bytes + 2, entry.epoch);
    bytes[6] = entry.answered;
    bytes[7] = entry.correct;
    bytes[8] = entry.newLearned;
    bytes[9] = entry.promoted;
  }

  static DayLogEntry decode(const uint8_t* bytes) {
    return {wp_storage_detail::readLe16(bytes), wp_storage_detail::readLe32(bytes + 2),
            bytes[6], bytes[7], bytes[8], bytes[9]};
  }
};

inline PetBranch evaluateBranch(WordPetEngine& engine, const GameplaySaveV3& save) {
  if (engine.pet.stage < 2 || engine.pet.branch != BRANCH_NONE) {
    return static_cast<PetBranch>(engine.pet.branch);
  }
  const auto& stat = engine.stat;
  const uint32_t accuracy = stat.answered ? uint64_t{stat.correct} * 100 / stat.answered : 0;
  const uint32_t avgMs = save.timedAnswers ? save.totalAnswerMs / save.timedAnswers : 4000;
  PetBranch branch = BRANCH_GUARDIAN;
  if (stat.answered >= 15 && avgMs <= 2200) branch = BRANCH_FLASH;
  else if (stat.answered >= 15 && accuracy >= 88) branch = BRANCH_SCHOLAR;
  else if (engine.day.totalDays < 5 && accuracy >= 75) branch = BRANCH_SCHOLAR;
  engine.pet.branch = branch;
  return branch;
}

inline const char* getBranchName(uint8_t branch, uint8_t stage) {
  if (stage == 0) return "词蛋";
  if (stage == 1) return "幼年小喵";
  switch (branch) {
    case BRANCH_SCHOLAR: return "学霸喵";
    case BRANCH_FLASH: return "闪电喵";
    case BRANCH_GUARDIAN: return "坚持喵";
    default: return stage == 2 ? "学霸喵" : "魔法喵";
  }
}

struct BranchPerks {
  uint8_t promotionBonusExp;
  uint16_t feverDurationMs;
  uint8_t dailyHungerDecay;
};

inline BranchPerks getBranchPerks(uint8_t branch) {
  return {static_cast<uint8_t>(branch == BRANCH_SCHOLAR ? 2 : 0),
          static_cast<uint16_t>(branch == BRANCH_FLASH ? 12000 : 10000),
          static_cast<uint8_t>(branch == BRANCH_GUARDIAN ? 20 : 30)};
}

namespace wp_gameplay_detail {
inline void grantFish(WordPetEngine& engine, uint16_t amount) {
  engine.grantCappedFish(amount);
}

template<std::size_t Capacity, class ComesBefore>
inline void insertWord(uint16_t (&words)[Capacity], uint8_t& count, uint16_t word, ComesBefore before) {
  uint8_t pos = count;
  while (pos > 0 && before(word, words[pos - 1])) --pos;
  if (pos == Capacity) return;
  if (count < Capacity) ++count;
  for (uint8_t i = count - 1; i > pos; --i) words[i] = words[i - 1];
  words[pos] = word;
}

inline bool studied(const WordState& word) { return word.box > 0 || word.lapses > 0; }
}  // namespace wp_gameplay_detail

inline constexpr uint8_t PET_FLAG_IN_BOX = 1;

inline uint8_t buildRescueBattle(const WordPetEngine& engine, uint16_t outWords[3]) {
  uint16_t ranked[3]{};
  uint8_t count = 0;
  const auto before = [&engine](uint16_t a, uint16_t b) {
    const auto& left = engine.words[a];
    const auto& right = engine.words[b];
    const bool leftOverdue = left.box && left.dueDay < engine.day.studyDay;
    const bool rightOverdue = right.box && right.dueDay < engine.day.studyDay;
    if (leftOverdue != rightOverdue) return leftOverdue;
    if (leftOverdue && left.dueDay != right.dueDay) return left.dueDay < right.dueDay;
    if (left.lapses != right.lapses) return left.lapses > right.lapses;
    return left.box < right.box;
  };
  for (uint16_t i = 0; i < engine.vocabCount; ++i) {
    if (wp_gameplay_detail::studied(engine.words[i])) {
      wp_gameplay_detail::insertWord(ranked, count, i, before);
    }
  }
  // A returning player who has never studied can still play the rescue.
  if (count == 0) {
    for (; count < 3 && count < engine.vocabCount; ++count) ranked[count] = count;
  }
  std::copy_n(ranked, count, outWords);
  return count;
}

struct RescueState {
  uint16_t words[3]{};
  uint8_t count = 0;
  uint8_t step = 0;
  bool active = false;
  bool showHint = false;

  bool start(const WordPetEngine& engine) {
    *this = {};
    active = (engine.pet.flags & PET_FLAG_IN_BOX) != 0;
    if (active) count = buildRescueBattle(engine, words);
    return active;
  }

  // The current word stays in place after a miss so the UI can show its hint.
  const char* submitAnswer(WordPetEngine& engine, bool correct) {
    if (!active || !(engine.pet.flags & PET_FLAG_IN_BOX)) return nullptr;
    if (step < count) {
      showHint = !correct;
      if (!correct) return nullptr;
      ++step;
    }
    if (step < count) return nullptr;
    active = false;
    engine.pet.flags &= ~PET_FLAG_IN_BOX;
    engine.pet.mood = std::min<unsigned>(100, engine.pet.mood + 20);
    wp_gameplay_detail::grantFish(engine, 3);
    return "小喵跳出纸箱啦!";
  }
};

enum BossPhase : uint8_t { BOSS_IDLE, BOSS_WAITING, BOSS_CHARGING, BOSS_WON, BOSS_LOST };

class BossBattle {
public:
  static constexpr uint32_t WAIT_MS = 7000;
  static constexpr uint32_t CHARGE_MS = 2500;
  static constexpr uint8_t MAX_HP = 5;
  static constexpr uint8_t MAX_SHIELD = 3;

  uint16_t words[MAX_HP]{};
  uint8_t bossHp = 0;
  uint8_t playerShield = 0;
  BossPhase phase = BOSS_IDLE;
  int ambientLight = 0;
  bool dodgeSuccess = false;
  bool chestDropped = false;

  bool active() const { return phase == BOSS_WAITING || phase == BOSS_CHARGING; }
  bool weekly() const { return weekly_; }
  uint16_t currentWord() const { return active() ? words[MAX_HP - bossHp] : UINT16_MAX; }

  uint32_t chargeElapsedMs(uint32_t nowMs) const {
    return phase == BOSS_CHARGING ? std::min(CHARGE_MS, nowMs - phaseStartedMs_) : 0;
  }

  void update(uint32_t nowMs) {
    if (phase == BOSS_WAITING && nowMs - phaseStartedMs_ >= WAIT_MS) {
      phase = BOSS_CHARGING;
      phaseStartedMs_ += WAIT_MS;
      dodgeSuccess = false;
    }
    if (phase == BOSS_CHARGING && nowMs - phaseStartedMs_ >= CHARGE_MS) {
      phase = --playerShield ? BOSS_WAITING : BOSS_LOST;
      phaseStartedMs_ = nowMs;
    }
  }

  // True signals a new dodge. GameplayV3 settles its fish reward for a weekly battle.
  bool updateLightDodge(int lightAdc, uint32_t nowMs) {
    return updateLightDodge(lightAdc, nowMs, -1);
  }

  bool updateLightDodge(int lightAdc, uint32_t nowMs, int darkness) {
    update(nowMs);
    if (!active() || lightAdc < 0) return false;
    const bool calibrated = darkness >= 0;
    const int sample = calibrated ? darkness : lightAdc;
    if (!hasAmbient_) {
      ambientLight = sample;
      hasAmbient_ = true;
    } else if (phase == BOSS_CHARGING) {
      const bool covered = calibrated ? darkness >= ambientLight + 150 :
          lightAdc < int64_t{ambientLight} * 65 / 100 || (ambientLight > 550 && lightAdc < 350);
      if (covered) return dodge(nowMs);
    } else {
      ambientLight = static_cast<int>((int64_t{ambientLight} * 7 + sample + 4) / 8);
    }
    return false;
  }

  bool triggerManualDodge(uint32_t nowMs) {
    update(nowMs);
    return phase == BOSS_CHARGING && dodge(nowMs);
  }

private:
  friend class GameplayV3;
  uint32_t phaseStartedMs_ = 0;
  uint16_t battleDay_ = 0;
  uint16_t pendingDodgeFish_ = 0;
  bool hasAmbient_ = false;
  bool weekly_ = false;

  bool dodge(uint32_t nowMs) {
    dodgeSuccess = true;
    phase = BOSS_WAITING;
    phaseStartedMs_ = nowMs;
    if (weekly_ && pendingDodgeFish_ < UINT16_MAX) ++pendingDodgeFish_;
    return true;
  }

  bool start(const WordPetEngine& engine, bool weekly, uint32_t nowMs, uint32_t (*rng)()) {
    *this = {};
    if (engine.vocabCount == 0) return false;
    uint8_t count = 0;
    const auto weaker = [&engine](uint16_t a, uint16_t b) {
      const auto& left = engine.words[a];
      const auto& right = engine.words[b];
      if (left.lapses != right.lapses) return left.lapses > right.lapses;
      if (left.box != right.box) return left.box < right.box;
      return left.dueDay < right.dueDay;
    };
    for (uint16_t i = 0; i < engine.vocabCount; ++i) {
      if (engine.words[i].lapses) wp_gameplay_detail::insertWord(words, count, i, weaker);
    }
    if (count < MAX_HP) {
      // Reservoir-sample remaining studied words without replacement in O(1) stack space.
      const uint8_t base = count;
      const uint8_t need = MAX_HP - base;
      uint16_t seen = 0;
      for (uint16_t i = 0; i < engine.vocabCount; ++i) {
        if (!engine.words[i].box || engine.words[i].lapses) continue;
        if (count < MAX_HP) {
          words[count++] = i;
          ++seen;
        } else {
          ++seen;
          if (rng) {
            const uint16_t pick = rng() % seen;
            if (pick < need) words[base + pick] = i;
          }
        }
      }
    }
    if (count == 0) {
      count = std::min<uint16_t>(MAX_HP, engine.vocabCount);
      for (uint8_t i = 0; i < count; ++i) words[i] = i;
    }
    // Keep five rounds for decks with fewer than five eligible words.
    for (uint8_t i = count; i < MAX_HP; ++i) words[i] = words[i % count];
    bossHp = MAX_HP;
    playerShield = MAX_SHIELD;
    phase = BOSS_WAITING;
    phaseStartedMs_ = nowMs;
    weekly_ = weekly;
    battleDay_ = engine.day.studyDay;
    return true;
  }

  void answer(bool correct, uint32_t nowMs) {
    update(nowMs);
    if (!active() || !correct) return;
    phase = --bossHp ? BOSS_WAITING : BOSS_WON;
    phaseStartedMs_ = nowMs;
  }
};

struct TrueFalsePuzzle {
  uint16_t wordIdx;
  uint16_t meaningIdx;
  bool isTrue;

  bool correctTap(uint8_t slot) const { return slot == (isTrue ? SLOT_RIGHT : SLOT_LEFT); }
};

// The caller supplies a same-POS word with a different meaning.
inline TrueFalsePuzzle buildTrueFalse(uint16_t wordIdx, uint16_t distractorIdx, uint32_t (*rng)()) {
  const bool isTrue = wordIdx == distractorIdx || !rng || rng() % 2 == 0;
  return {wordIdx, isTrue ? wordIdx : distractorIdx, isTrue};
}

struct SyllablePuzzle {
  // Views borrow the source word, typically a string in the vocabulary pack.
  std::string_view chunks[3]{};
  uint8_t slotToChunk[4]{0xFF, 0xFF, 0xFF, 0xFF};
  uint8_t taps[3]{};
  uint8_t step = 0;

  bool complete() const { return step == 3; }

  bool tap(uint8_t slot) {
    if (complete() || slot > SLOT_LEFT || slotToChunk[slot] >= 3 ||
        chunks[slotToChunk[slot]] != chunks[step] || chunks[step].empty()) return false;
    for (uint8_t i = 0; i < step; ++i) {
      if (taps[i] == slot) return false;
    }
    taps[step++] = slot;
    return true;
  }

  bool undo() {
    if (!step) return false;
    --step;
    return true;
  }

  void reset() { step = 0; }
};

namespace wp_gameplay_detail {
inline char asciiLower(char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

inline bool vowel(char c) {
  return std::string_view("aeiouy").find(asciiLower(c)) != std::string_view::npos;
}

inline bool onsetPair(char first, char second) {
  constexpr std::string_view pairs[] = {
    "bl", "br", "ch", "cl", "cr", "dr", "fl", "fr", "gl", "gr", "ph", "pl", "pr",
    "sc", "sh", "sk", "sl", "sm", "sn", "sp", "st", "sw", "th", "tr", "tw", "wh", "wr"
  };
  for (auto pair : pairs) {
    if (pair[0] == asciiLower(first) && pair[1] == asciiLower(second)) return true;
  }
  return false;
}

inline std::size_t closestSyllableCut(std::string_view wordText, std::size_t target,
                                      std::size_t low, std::size_t high) {
  const std::size_t size = wordText.size();
  std::size_t best = std::clamp(target, low, high);
  std::size_t bestDistance = size;
  std::size_t previousVowel = size;
  for (std::size_t i = 0; i < size; ++i) {
    if (!vowel(wordText[i])) continue;
    if (previousVowel < size && i - previousVowel > 1) {
      std::size_t cut = i - 1;
      if (i - previousVowel > 2 && onsetPair(wordText[i - 2], wordText[i - 1])) --cut;
      // Preserve a closed first chunk in initial vowel + consonant words such as "abandon".
      if (cut == 1) cut = i;
      const std::size_t distance = cut > target ? cut - target : target - cut;
      if (cut >= low && cut <= high && distance < bestDistance) {
        bestDistance = distance;
        best = cut;
      }
    }
    previousVowel = i;
  }
  return best;
}
}  // namespace wp_gameplay_detail

inline bool buildSyllablePuzzle(const char* wordEn, uint32_t (*rng)(), SyllablePuzzle& out) {
  out = {};
  if (!wordEn) return false;
  const std::string_view wordText(wordEn);
  const std::size_t size = wordText.size();
  if (size < 6) return false;
  const std::size_t first = wp_gameplay_detail::closestSyllableCut(wordText, size / 3, 2, size - 4);
  const std::size_t second = wp_gameplay_detail::closestSyllableCut(wordText, size - size / 3, first + 2, size - 2);
  out.chunks[0] = wordText.substr(0, first);
  out.chunks[1] = wordText.substr(first, second - first);
  out.chunks[2] = wordText.substr(second);
  constexpr uint8_t permutations[][3] = {{0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
  const auto& order = permutations[rng ? rng() % 5 : 0];
  out.slotToChunk[SLOT_LEFT] = order[0];
  out.slotToChunk[SLOT_UP] = order[1];
  out.slotToChunk[SLOT_RIGHT] = order[2];
  return true;
}

enum Festival : uint8_t {
  FEST_NONE, FEST_NEW_YEAR, FEST_SPRING, FEST_CHILDREN, FEST_MID_AUTUMN, FEST_XMAS
};

struct FestivalInfo {
  Festival festival;
  const char* title;
  uint8_t bonusFish;
};

inline FestivalInfo detectFestival(uint32_t epoch, int16_t tzMin) {
  if (!epoch) return {FEST_NONE, "", 0};
  const int64_t local = int64_t{epoch} + int64_t{tzMin} * 60;
  const int64_t days = (local < 0 ? local - 86399 : local) / 86400;
  // Howard Hinnant's civil_from_days, omitting the unused year.
  const int64_t z = days + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  const unsigned day = doy - (153 * mp + 2) / 5 + 1;
  const unsigned month = mp < 10 ? mp + 3 : mp - 9;
  if (month == 1 && day <= 3) return {FEST_NEW_YEAR, "元旦快乐", 2};
  if ((month == 1 && day >= 25) || (month == 2 && day <= 18)) return {FEST_SPRING, "春节快乐", 2};
  if (month == 6 && day <= 3) return {FEST_CHILDREN, "儿童节快乐", 2};
  if (month == 9 && day >= 15) return {FEST_MID_AUTUMN, "中秋快乐", 2};
  if (month == 12 && day >= 24 && day <= 26) return {FEST_XMAS, "圣诞快乐", 2};
  return {FEST_NONE, "", 0};
}

class GameplayV3 {
public:
  static constexpr uint8_t CHEST_DECO_FLAG = 0x80;
  static constexpr uint8_t DECO_PRICES[4] = {12, 18, 15, 24};
  static constexpr uint8_t SHIELD_PRICE = 25;
  static constexpr uint8_t MAX_SHIELDS = 2;
  static constexpr uint8_t DAILY_MINI_FISH_CAP = 10;
  GameplaySaveV3 save;
  GameplaySaveV35 v35;

  int normalizedLightDarkness(int adc) const {
    const int span = int{v35.lightDarkAdc} - v35.lightBrightAdc;
    if (!v35.lightCalibrated || (span > -40 && span < 40)) return -1;
    return std::clamp((adc - v35.lightBrightAdc) * 1000 / span, 0, 1000);
  }

  uint8_t miniFishRemaining() const {
    return DAILY_MINI_FISH_CAP - std::min<uint8_t>(DAILY_MINI_FISH_CAP, v35.dailyMiniFish);
  }

  uint8_t grantMiniFish(WordPetEngine& engine, uint16_t amount) {
    const uint8_t granted = engine.grantCappedFish(std::min<uint16_t>(miniFishRemaining(), amount));
    v35.dailyMiniFish += granted;
    return granted;
  }

  bool buyStreakShield(WordPetEngine& engine) {
    if (v35.streakShields >= MAX_SHIELDS || engine.pet.fish < SHIELD_PRICE) return false;
    engine.pet.fish -= SHIELD_PRICE;
    ++v35.streakShields;
    return true;
  }

  bool recordDailyCompletion(uint16_t studyDay, uint32_t calDay = 0) {
    if (studyDay <= v35.lastStreakDay) return false;
    uint32_t gap = studyDay - v35.lastStreakDay - 1;
    if (v35.lastStreakCalDay && calDay > v35.lastStreakCalDay) {
      gap = std::max(gap, calDay - v35.lastStreakCalDay - 1);
    }
    if (v35.streakDays && gap <= v35.streakShields) {
      v35.streakShields -= gap;
      v35.streakDays = std::min<uint32_t>(UINT16_MAX, uint32_t{v35.streakDays} + gap + 1);
    } else {
      v35.streakDays = 1;
    }
    v35.bestStreak = std::max<uint16_t>(+v35.bestStreak, +v35.streakDays);
    v35.lastStreakDay = studyDay;
    v35.lastStreakCalDay = calDay;
    return true;
  }

  bool advanceCalendarDay(WordPetEngine& engine, uint32_t epoch) {
    uint32_t anchor = v35.lastAdvanceCalDay;
    if (v35.offlineDayAdvanced) {
      const uint32_t calDay = WordPetEngine::localStudyCalendarDay(epoch, engine.day.tzMin);
      if (calDay && calDay >= anchor) {
        // One offline rollover already covered the transition before sync.
        anchor = calDay;
        v35.offlineDayAdvanced = false;
      }
    }
    const bool advanced = engine.advanceIfCalendarDayChanged(epoch, engine.day.tzMin, anchor);
    v35.lastAdvanceCalDay = anchor;
    return advanced;
  }

  static bool isWordTamed(const WordState& w) { return w.hist != 0 || w.box >= 1; }

  static uint16_t countTamedWords(const WordPetEngine& engine) {
    return std::count_if(engine.words, engine.words + engine.vocabCount, isWordTamed);
  }

  PetBranch evaluateBranch(WordPetEngine& engine) const { return ::evaluateBranch(engine, save); }

  void recordAnswerTime(uint32_t elapsedMs) {
    // Keep the numerator and denominator paired even at their representable limits.
    if (UINT32_MAX - save.totalAnswerMs < elapsedMs || save.timedAnswers == UINT32_MAX) return;
    save.totalAnswerMs += elapsedMs;
    ++save.timedAnswers;
  }

  void recordSeen(uint32_t epoch) {
    if (epoch > save.lastSeenEpoch) save.lastSeenEpoch = epoch;
  }

  bool shouldEnterBox(const WordPetEngine& engine, uint32_t nowEpoch) const {
    const uint16_t threshold = std::max<uint16_t>(40, std::max<uint8_t>(1, engine.cfg.newPerDay) * 6);
    return engine.countOverdueWords() >= threshold ||
           (save.lastSeenEpoch && nowEpoch > save.lastSeenEpoch &&
            nowEpoch - save.lastSeenEpoch >= 3u * 86400u);
  }

  bool shouldEnterBox(WordPetEngine& engine, uint32_t nowEpoch) const {
    const bool triggered = shouldEnterBox(static_cast<const WordPetEngine&>(engine), nowEpoch);
    if (triggered) engine.pet.flags |= PET_FLAG_IN_BOX;
    return triggered;
  }

  bool isBossReady(const WordPetEngine& engine) const {
    const uint16_t day = engine.day.studyDay;
    return day >= 7 && day % 7 == 0 && save.lastBossDay < day;
  }

  // A menu launch uses the weekly battle if available, otherwise it is reward-free practice.
  bool startBoss(const WordPetEngine& engine, BossBattle& battle, uint32_t nowMs,
                 uint32_t (*rng)() = nullptr, bool manualPractice = false) const {
    const bool weekly = isBossReady(engine);
    if (battle.active() || battle.chestDropped || (!weekly && !manualPractice)) return false;
    return battle.start(engine, weekly, nowMs, rng);
  }

  bool updateLightDodge(WordPetEngine& engine, BossBattle& battle, int lightAdc, uint32_t nowMs) {
    const bool dodged = battle.updateLightDodge(lightAdc, nowMs, normalizedLightDarkness(lightAdc));
    collectDodgeFish(engine, battle);
    return dodged;
  }

  bool triggerManualDodge(WordPetEngine& engine, BossBattle& battle, uint32_t nowMs) {
    const bool dodged = battle.triggerManualDodge(nowMs);
    collectDodgeFish(engine, battle);
    return dodged;
  }

  BossPhase submitBossAnswer(WordPetEngine& engine, BossBattle& battle, bool correct, uint32_t nowMs) {
    collectDodgeFish(engine, battle);
    if (!battle.active()) return battle.phase;
    battle.answer(correct, nowMs);
    if (battle.phase == BOSS_WON && battle.weekly_ && save.lastBossDay < battle.battleDay_) {
      save.lastBossDay = battle.battleDay_;
      if (save.bossWins < UINT8_MAX) ++save.bossWins;
      wp_gameplay_detail::grantFish(engine, 8);
      battle.chestDropped = true;
    }
    return battle.phase;
  }

  void exitBoss(WordPetEngine& engine, BossBattle& battle) {
    collectDodgeFish(engine, battle);
    if (battle.active()) battle.phase = BOSS_IDLE;
  }

  uint8_t claimBossChest(WordPetEngine& engine, BossBattle& battle, uint32_t (*rng)()) {
    if (!battle.chestDropped) return 0;
    battle.chestDropped = false;
    return openGoldenChest(engine, rng);
  }

  bool buyOrToggleDeco(WordPetEngine& engine, uint8_t decoIdx, bool& outBought) {
    outBought = false;
    if (decoIdx >= 4) return false;
    const uint8_t bit = 1u << decoIdx;
    if (save.decoOwned & bit) {
      save.decoEquipped ^= bit;
      return true;
    }
    const uint8_t price = DECO_PRICES[decoIdx];
    if (engine.pet.fish < price) return false;
    engine.pet.fish -= price;
    save.decoOwned |= bit;
    save.decoEquipped |= bit;
    outBought = true;
    return true;
  }

  // Returns fish awarded (4–8) or CHEST_DECO_FLAG | DecoBit.
  uint8_t openGoldenChest(WordPetEngine& engine, uint32_t (*rng)()) {
    if (save.chestsOpened < UINT8_MAX) ++save.chestsOpened;
    uint8_t available[4], count = 0;
    for (uint8_t i = 0; i < 4; ++i) {
      if (!(save.decoOwned & (1u << i))) available[count++] = 1u << i;
    }
    if (count && rng && rng() % 100 < 35) {
      const uint8_t bit = available[rng() % count];
      save.decoOwned |= bit;
      return CHEST_DECO_FLAG | bit;
    }
    const uint8_t fish = 4 + (rng ? rng() % 5 : 0);
    wp_gameplay_detail::grantFish(engine, fish);
    return fish;
  }

  bool markMonsterTamed(uint16_t wordIdx) {
    if (wordIdx >= WP_MAX_WORDS) return false;
    const bool newlyTamed = !isMonsterTamed(wordIdx);
    save.tamedBits[wordIdx / 8] |= 1u << (wordIdx % 8);
    return newlyTamed;
  }

  bool isMonsterTamed(uint16_t wordIdx) const {
    return wordIdx < WP_MAX_WORDS && (save.tamedBits[wordIdx / 8] & (1u << (wordIdx % 8)));
  }

  uint16_t countTamedMonsters(uint16_t vocabCount) const {
    uint16_t count = 0;
    for (uint16_t i = 0; i < std::min(vocabCount, WP_MAX_WORDS); ++i) count += isMonsterTamed(i);
    return count;
  }

  static constexpr std::size_t V35_SAVE_BYTES = sizeof(GameplaySaveV35);

  bool decodeV35(const uint8_t* bytes, std::size_t size) {
    if (!bytes || size != V35_SAVE_BYTES || bytes[0] != 1) return false;
    using namespace wp_storage_detail;
    v35.ver = bytes[0];
    v35.lightCalibrated = bytes[1] != 0;
    v35.lightBrightAdc = readLe16(bytes + 2);
    v35.lightDarkAdc = readLe16(bytes + 4);
    v35.streakDays = readLe16(bytes + 6);
    v35.bestStreak = readLe16(bytes + 8);
    v35.streakShields = std::min(MAX_SHIELDS, bytes[10]);
    v35.dailyMiniFish = std::min(DAILY_MINI_FISH_CAP, bytes[11]);
    v35.lastAdvanceCalDay = readLe32(bytes + 12);
    for (uint8_t i = 0; i < 4; ++i) {
      v35.slotBox2[i] = readLe16(bytes + 16 + i * 2);
      v35.slotBox4[i] = readLe16(bytes + 24 + i * 2);
      v35.slotBox5[i] = readLe16(bytes + 32 + i * 2);
    }
    v35.bestSprintScore = readLe16(bytes + 40);
    v35.bestSyllableCleared = readLe16(bytes + 42);
    v35.lastStreakDay = readLe16(bytes + 44);
    v35.offlineDayAdvanced = bytes[46] != 0;
    v35.lastStreakCalDay = readLe32(bytes + 47);
    return true;
  }

  void encodeV35(uint8_t (&bytes)[V35_SAVE_BYTES]) const {
    using namespace wp_storage_detail;
    bytes[0] = v35.ver;
    bytes[1] = v35.lightCalibrated;
    writeLe16(bytes + 2, v35.lightBrightAdc);
    writeLe16(bytes + 4, v35.lightDarkAdc);
    writeLe16(bytes + 6, v35.streakDays);
    writeLe16(bytes + 8, v35.bestStreak);
    bytes[10] = v35.streakShields;
    bytes[11] = v35.dailyMiniFish;
    writeLe32(bytes + 12, v35.lastAdvanceCalDay);
    for (uint8_t i = 0; i < 4; ++i) {
      writeLe16(bytes + 16 + i * 2, v35.slotBox2[i]);
      writeLe16(bytes + 24 + i * 2, v35.slotBox4[i]);
      writeLe16(bytes + 32 + i * 2, v35.slotBox5[i]);
    }
    writeLe16(bytes + 40, v35.bestSprintScore);
    writeLe16(bytes + 42, v35.bestSyllableCleared);
    writeLe16(bytes + 44, v35.lastStreakDay);
    bytes[46] = v35.offlineDayAdvanced;
    writeLe32(bytes + 47, v35.lastStreakCalDay);
  }

#ifdef ARDUINO
  bool loadV35() {
    Preferences prefs;
    v35 = {};
    if (!prefs.begin("wp2", false)) return false;
    if (!prefs.isKey("v35")) return true;
    uint8_t bytes[V35_SAVE_BYTES];
    return prefs.getBytesLength("v35") == sizeof(bytes) &&
           prefs.getBytes("v35", bytes, sizeof(bytes)) == sizeof(bytes) &&
           decodeV35(bytes, sizeof(bytes));
  }

  bool flushV35() const {
    Preferences prefs;
    if (!prefs.begin("wp2", false)) return false;
    uint8_t bytes[V35_SAVE_BYTES];
    encodeV35(bytes);
    return prefs.putBytes("v35", bytes, sizeof(bytes)) == sizeof(bytes);
  }

  // A missing v3 key is a new extension save, including when wp2 predates v3.
  bool load() {
    Preferences prefs;
    // Read/write begin also handles a completely new NVS namespace.
    if (!prefs.begin("wp2", false)) return false;
    if (!prefs.isKey("v3")) {
      save = {};
      return true;
    }
    uint8_t bytes[SAVE_BYTES];
    if (prefs.getBytesLength("v3") != sizeof(bytes) ||
        prefs.getBytes("v3", bytes, sizeof(bytes)) != sizeof(bytes)) return false;
    using namespace wp_storage_detail;
    save.decoOwned = bytes[0] & 0x0F;
    save.decoEquipped = bytes[1] & save.decoOwned;
    save.chestsOpened = bytes[2];
    save.bossWins = bytes[3];
    save.lastBossDay = readLe16(bytes + 4);
    save.totalAnswerMs = readLe32(bytes + 6);
    save.timedAnswers = readLe32(bytes + 10);
    save.lastSeenEpoch = readLe32(bytes + 14);
    std::memcpy(save.tamedBits, bytes + 18, sizeof(save.tamedBits));
    return true;
  }

  bool flush() const {
    Preferences prefs;
    if (!prefs.begin("wp2", false)) return false;
    using namespace wp_storage_detail;
    uint8_t bytes[SAVE_BYTES] = {save.decoOwned, save.decoEquipped, save.chestsOpened, save.bossWins};
    writeLe16(bytes + 4, save.lastBossDay);
    writeLe32(bytes + 6, save.totalAnswerMs);
    writeLe32(bytes + 10, save.timedAnswers);
    writeLe32(bytes + 14, save.lastSeenEpoch);
    std::memcpy(bytes + 18, save.tamedBits, sizeof(save.tamedBits));
    return prefs.putBytes("v3", bytes, sizeof(bytes)) == sizeof(bytes);
  }
#endif

private:
#ifdef ARDUINO
  static constexpr std::size_t SAVE_BYTES = 18 + WordPetEngine::BITMAP_BYTES;
#endif

  static void collectDodgeFish(WordPetEngine& engine, BossBattle& battle) {
    wp_gameplay_detail::grantFish(engine, battle.pendingDodgeFish_);
    battle.pendingDodgeFish_ = 0;
  }
};
