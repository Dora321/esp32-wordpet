#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>

#include "study_v38.h"

static constexpr uint16_t WP_MAX_WORDS = 1024;
static constexpr uint8_t LEITNER_INTERVALS[8] = {0, 1, 2, 4, 7, 14, 30, 60};

struct __attribute__((packed)) WordState {
  uint16_t dueDay = 0xFFFF;
  uint8_t box : 3;
  uint8_t lapses : 5;
  uint8_t hist = 0;
};
static_assert(sizeof(WordState) == 4, "WordState must be 4 bytes");

struct PetSaveV2 {
  uint8_t stage = 0;
  uint8_t branch = 0;
  uint8_t hunger = 80;
  uint8_t mood = 85;
  uint8_t flags = 0;
  uint16_t fish = 5;
  uint16_t lv = 1;
  uint16_t exp = 0;
};

struct DaySaveV2 {
  uint16_t studyDay = 1;
  uint16_t totalDays = 1;
  uint8_t expToday = 0;
  uint8_t goldenLeft = 2;
  uint8_t dayFlags = 0;
  uint32_t lastSyncEpoch = 0;
  int16_t tzMin = 480;
  uint32_t uptimeSinceAdvanceS = 0;
};

struct StatSaveV2 {
  uint32_t answered = 0;
  uint32_t correct = 0;
  uint16_t bestCombo = 0;
  uint16_t monstersDefeated = 0;
};

struct CfgSaveV2 {
  uint8_t sound = 1;
  uint8_t volume = 2;
  uint8_t activePack = 0;
  uint8_t newPerDay = 10;
};

enum CrossSlot : uint8_t { SLOT_UP = 0, SLOT_RIGHT = 1, SLOT_DOWN = 2, SLOT_LEFT = 3 };

struct ExpeditionItem {
  uint16_t wordIdx;
  uint8_t hp;
  uint8_t maxHp;
  uint8_t stageStep;
  uint8_t isNew : 1;
  uint8_t isDue : 1;
  uint8_t flashcardDone : 1;
  uint8_t firstOfDayDone : 1;
  uint8_t isRequeue : 1;
  uint8_t requeuedOnce : 1;
  uint8_t requeuedFromNew : 1;
};
static_assert(sizeof(ExpeditionItem) == 6, "Expedition flags must fit in one byte");

struct ExpeditionSummary {
  uint16_t answered, correct, promoted, newLearned, monstersDefeated, fishEarned, expEarned;
  bool wasGolden;
};

struct AnswerOutcome {
  bool correct;
  bool monsterDefeated;
  bool promoted;
  uint16_t fishGained, expGained;
  uint8_t combo;
  bool comboBroken;
  bool feverTriggered;
};

inline uint16_t expForNextLevel(uint8_t lv) {
  return static_cast<uint16_t>(40 + 25 * (std::max<int>(1, lv) - 1));
}

inline void assignCrossSlots(const uint16_t optPixelWidths[4], int correctOptIdx,
                             uint32_t (*rng)(), uint8_t outSlotToOpt[4],
                             uint8_t& outCorrectSlot, bool& outFallbackList,
                             uint16_t maxSideWidthPx = 72) {
  uint8_t order[4] = {0, 1, 2, 3};
  if (rng) {
    for (unsigned i = 3; i > 0; --i) std::swap(order[i], order[rng() % (i + 1)]);
  }
  // Stable insertion sort preserves the shuffled order inside width ties.
  for (unsigned i = 1; i < 4; ++i) {
    const uint8_t option = order[i];
    unsigned j = i;
    while (j > 0 && optPixelWidths[option] > optPixelWidths[order[j - 1]]) {
      order[j] = order[j - 1];
      --j;
    }
    order[j] = option;
  }
  if (rng && (rng() >> 31)) std::swap(order[0], order[1]);
  if (rng && (rng() >> 31)) std::swap(order[2], order[3]);
  outSlotToOpt[SLOT_UP] = order[0];
  outSlotToOpt[SLOT_DOWN] = order[1];
  outSlotToOpt[SLOT_LEFT] = order[2];
  outSlotToOpt[SLOT_RIGHT] = order[3];
  outFallbackList = optPixelWidths[order[2]] > maxSideWidthPx ||
                    optPixelWidths[order[3]] > maxSideWidthPx;
  outCorrectSlot = 0xFF;
  for (uint8_t slot = 0; slot < 4; ++slot) {
    if (outSlotToOpt[slot] == correctOptIdx) outCorrectSlot = slot;
  }
}

class WordPetEngine {
public:
  enum Mode : uint8_t { IDLE, DAILY_EXPEDITION, FREE_PRACTICE, FLASHCARDS, WEAK_FIVE };
  static constexpr uint32_t DAY_UPTIME_S = 57600;
  static constexpr std::size_t BITMAP_BYTES = (WP_MAX_WORDS + 7) / 8;

  PetSaveV2 pet;
  DaySaveV2 day;
  StatSaveV2 stat;
  CfgSaveV2 cfg;
  WordState words[WP_MAX_WORDS]{};
  uint8_t firstTodayBits[BITMAP_BYTES]{};
  uint8_t queuedForQuizBits[BITMAP_BYTES]{};
  uint8_t newStudiedToday = 0;
  uint8_t earlyCorrectCounter = 0;

  ExpeditionItem items[WP_MAX_WORDS]{};
  ExpeditionSummary summary{};
  WeakFiveTracker weakFive{};
  uint16_t vocabCount = 0;
  uint16_t itemCount = 0;
  uint16_t itemIndex = 0;
  Mode mode = IDLE;
  bool expeditionFinished = false;

  void reset(uint16_t count) {
    pet = {};
    day = {};
    stat = {};
    cfg = {};
    std::fill_n(words, WP_MAX_WORDS, WordState{});
    std::fill_n(firstTodayBits, BITMAP_BYTES, 0);
    std::fill_n(queuedForQuizBits, BITMAP_BYTES, 0);
    newStudiedToday = 0;
    earlyCorrectCounter = 0;
    startSession(IDLE, count);
  }

  bool onColdBoot() {
    if (!(day.dayFlags & 1)) return false;
    advanceStudyDay();
    return true;
  }

  bool tickUptime(uint32_t deltaSec) {
    if (static_cast<uint64_t>(day.uptimeSinceAdvanceS) + deltaSec < DAY_UPTIME_S) {
      day.uptimeSinceAdvanceS += deltaSec;
      return false;
    }
    advanceStudyDay();
    return true;
  }

  static uint32_t localStudyCalendarDay(uint32_t epoch, int16_t tzMin) {
    if (!epoch) return 0;
    return std::max<int64_t>(0, (int64_t{epoch} + tzMin * 60 - 4 * 3600) / 86400);
  }

  bool advanceIfCalendarDayChanged(uint32_t nowEpoch, int16_t tzMin, uint32_t& lastAdvanceCalDay) {
    if (!nowEpoch) return false;
    const uint32_t calDay = localStudyCalendarDay(nowEpoch, tzMin);
    if (!lastAdvanceCalDay) {
      lastAdvanceCalDay = calDay;
    } else if (calDay > lastAdvanceCalDay) {
      lastAdvanceCalDay = calDay;
      advanceStudyDay();
      return true;
    }
    return false;
  }

  bool firstAnsweredToday(uint16_t wordIdx) const {
    return wordIdx < vocabCount && hasBit(firstTodayBits, wordIdx);
  }

  uint16_t startDailyExpedition(uint16_t count, uint32_t (*rng)()) {
    startSession(DAILY_EXPEDITION, count);
    summary.wasGolden = day.goldenLeft > 0;

    uint16_t* candidates = candidatesBuf_;
    uint16_t size = 0;
    for (uint16_t i = 0; i < vocabCount; ++i) {
      if (isDue(words[i]) && !firstAnsweredToday(i)) candidates[size++] = i;
    }
    std::sort(candidates, candidates + size, [this](uint16_t a, uint16_t b) {
      if (words[a].dueDay != words[b].dueDay) return words[a].dueDay < words[b].dueDay;
      if (words[a].lapses != words[b].lapses) return words[a].lapses > words[b].lapses;
      if (isQueued(a) != isQueued(b)) return isQueued(a);
      return a < b;
    });
    uint8_t* selected = selectedBuf_;
    std::fill_n(selected, BITMAP_BYTES, 0);
    const auto reviewLimit = std::clamp<uint16_t>((size + 1) / 2, 15, 30);
    for (uint16_t i = 0; i < std::min(reviewLimit, size); ++i) {
      const uint16_t wordIdx = candidates[i];
      addItem(wordIdx, words[wordIdx].lapses >= 2 ? 2 : 1, false, true);
      setBit(selected, wordIdx);
    }

    size = 0;
    for (uint16_t i = 0; i < vocabCount; ++i) {
      if (words[i].box == 0 && !firstAnsweredToday(i)) candidates[size++] = i;
    }
    shuffle(candidates, size, rng);
    const uint8_t newLimit = dailyNewLimit();
    uint16_t newItems = 0;
    for (bool queued : {true, false}) {
      for (uint16_t i = 0; i < size && newItems < newLimit; ++i) {
        const uint16_t wordIdx = candidates[i];
        if (isQueued(wordIdx) != queued) continue;
        addItem(wordIdx, 3, true, false);
        setBit(selected, wordIdx);
        ++newItems;
      }
    }

    size = 0;
    for (uint16_t i = 0; i < vocabCount; ++i) {
      if (words[i].box >= 1 && !hasBit(selected, i) &&
          (!isDue(words[i]) || firstAnsweredToday(i))) candidates[size++] = i;
    }
    std::sort(candidates, candidates + size, [this](uint16_t a, uint16_t b) {
      if (isQueued(a) != isQueued(b)) return isQueued(a);
      if (words[a].lapses != words[b].lapses) return words[a].lapses > words[b].lapses;
      if (words[a].box != words[b].box) return words[a].box < words[b].box;
      return a < b;
    });
    for (uint16_t i = 0; i < size && (itemCount < 8 || isQueued(candidates[i])); ++i) {
      addItem(candidates[i], 2, false, false);
    }
    if (itemCount == 0) mode = IDLE;
    return itemCount;
  }

  uint16_t startFreePractice(uint16_t count, bool wrongOnly, uint32_t (*rng)()) {
    startSession(FREE_PRACTICE, count);
    for (uint16_t i = 0; i < vocabCount; ++i) {
      if (!wrongOnly || words[i].lapses > 0) addItem(i, 1, false, false);
    }
    shuffle(items, itemCount, rng);
    std::partition(items, items + itemCount,
                   [this](const ExpeditionItem& item) { return isQueued(item.wordIdx); });
    if (itemCount == 0) mode = IDLE;
    return itemCount;
  }

  uint16_t startWeakFiveChallenge(uint16_t count, uint32_t (*rng)()) {
    startSession(WEAK_FIVE, count);
    uint16_t* candidates = candidatesBuf_;
    uint16_t size = 0;
    for (uint16_t i = 0; i < vocabCount; ++i) {
      const WordState& word = words[i];
      if (word.box >= 1 && (word.lapses > 0 || (word.hist & 0x0F) != 0x0F)) {
        candidates[size++] = i;
      }
    }
    if (size == 0) {
      mode = IDLE;
      return 0;
    }
    const uint16_t limit = std::min<uint16_t>(WeakFiveTracker::Limit, size);
    // Rotate the index order for equal scores while keeping every rank criterion intact.
    const uint16_t tieStart = rng ? rng() % vocabCount : 0;
    std::partial_sort(candidates, candidates + limit, candidates + size,
                      [this, tieStart](uint16_t a, uint16_t b) {
      const WordState& left = words[a];
      const WordState& right = words[b];
      if (isDue(left) != isDue(right)) return isDue(left);
      const int leftHits = __builtin_popcount(left.hist & 0x0F);
      const int rightHits = __builtin_popcount(right.hist & 0x0F);
      if (leftHits != rightHits) return leftHits < rightHits;
      if (left.lapses != right.lapses) return left.lapses > right.lapses;
      if (left.box != right.box) return left.box < right.box;
      if ((a < tieStart) != (b < tieStart)) return a >= tieStart;
      return a < b;
    });
    for (uint16_t i = 0; i < limit; ++i) addItem(candidates[i], 1, false, false);
    weakFive.total = static_cast<uint8_t>(limit);
    return itemCount;
  }

  uint16_t startFlashcardDeck(uint16_t count, uint32_t (*rng)()) {
    startSession(FLASHCARDS, count);
    for (uint16_t i = 0; i < vocabCount; ++i) addItem(i, 0, false, false);
    shuffle(items, itemCount, rng);
    if (itemCount == 0) mode = IDLE;
    return itemCount;
  }

  ExpeditionItem* currentItem() { return mode != IDLE ? &items[itemIndex] : nullptr; }
  const ExpeditionItem* currentItem() const {
    return mode != IDLE ? &items[itemIndex] : nullptr;
  }

  bool canPromoteItem(uint16_t index) const {
    if (mode != DAILY_EXPEDITION || index >= itemCount) return false;
    const ExpeditionItem& item = items[index];
    return !item.isRequeue && (item.isDue || item.isNew) &&
           !firstAnsweredToday(item.wordIdx) && words[item.wordIdx].box < 7;
  }

  void markFlashcardKnown(uint16_t wordIdx) {
    if (wordIdx < vocabCount) setBit(queuedForQuizBits, wordIdx);
  }

  void markIntroSeen() {
    if (mode == DAILY_EXPEDITION) {
      if (ExpeditionItem* item = currentItem()) item->flashcardDone = true;
    }
  }

  void advanceFlashcard() {
    if (mode == FLASHCARDS && ++itemIndex == itemCount) mode = IDLE;
  }

  void seedCombo(uint8_t combo) { combo_ = combo; }
  uint8_t combo() const { return combo_; }

  void cancelExpedition() {
    mode = IDLE;
    expeditionFinished = false;
  }

  QuestionType currentQuestionType() const {
    const ExpeditionItem* item = currentItem();
    if (!item) return Q_EN_TO_CN;
    if (item->isNew) return static_cast<QuestionType>(item->stageStep);
    if (item->stageStep > 0) return Q_FILL_BLANK;
    return words[item->wordIdx].box >= 3 ? Q_CN_TO_EN : Q_EN_TO_CN;
  }

  AnswerOutcome submitAnswer(bool correct, bool isDontKnow = false) {
    return submitAnswer(correct, currentQuestionType(), isDontKnow);
  }

  AnswerOutcome submitAnswer(bool correct, QuestionType type, bool isDontKnow = false,
                             bool preserveCombo = false, uint8_t comboBonus = 0) {
    AnswerOutcome result{};
    if ((mode != DAILY_EXPEDITION && mode != FREE_PRACTICE && mode != WEAK_FIVE) ||
        !currentItem()) return result;

    ExpeditionItem& item = *currentItem();
    if (item.isNew && type != currentQuestionType()) return result;
    correct = correct && !isDontKnow;
    result.correct = correct;
    if (mode == WEAK_FIVE && !item.isRequeue) weakFive.recordFirstAttempt(correct);
    if ((mode == DAILY_EXPEDITION || mode == WEAK_FIVE) && !correct && !item.isRequeue &&
        !item.requeuedOnce && itemCount < WP_MAX_WORDS) {
      item.requeuedOnce = true;
      const uint16_t retry = mode == WEAK_FIVE ? WeakFiveTracker::retryPosition(itemIndex, itemCount)
                                               : itemCount;
      std::move_backward(items + retry, items + itemCount, items + itemCount + 1);
      items[retry] = {item.wordIdx, 1, 1, 0, false, false, true, true, true, true, item.isNew};
      ++itemCount;
    }
    if (item.isNew) item.flashcardDone = true;
    clearBit(queuedForQuizBits, item.wordIdx);
    stat.answered = addCapped<uint32_t>(stat.answered, 1);
    ++summary.answered;
    if (correct) {
      ++summary.correct;
      stat.correct = addCapped<uint32_t>(stat.correct, 1);
      const uint8_t previousCombo = combo_;
      combo_ = addCapped<uint8_t>(combo_, uint16_t{1} + comboBonus);
      stat.bestCombo = std::max<uint16_t>(stat.bestCombo, combo_);
      result.feverTriggered = previousCombo < 5 && combo_ >= 5;
      ++item.stageStep;
      result.monsterDefeated = --item.hp == 0;
    } else {
      if (!preserveCombo) {
        result.comboBroken = combo_ > 0;
        combo_ = 0;
      }
      if (!isDontKnow) pet.mood = pet.mood > 6 ? pet.mood - 6 : 0;
    }
    result.combo = combo_;

    const bool eligible = (item.isDue || item.isNew) && !firstAnsweredToday(item.wordIdx);
    if (eligible && (!correct || !item.isNew || result.monsterDefeated)) {
      item.firstOfDayDone = true;
      setBit(firstTodayBits, item.wordIdx);
      if (item.isNew) ++newStudiedToday;
      updateWord(item.wordIdx, correct, type, result);
      if (correct) grantStudyReward(item.isNew, result);
    }

    if (result.monsterDefeated) {
      ++summary.monstersDefeated;
      stat.monstersDefeated = addCapped<uint16_t>(stat.monstersDefeated, 1);
    }
    summary.fishEarned = addCapped<uint16_t>(summary.fishEarned, result.fishGained);
    summary.expEarned = addCapped<uint16_t>(summary.expEarned, result.expGained);
    if ((!correct || result.monsterDefeated) && ++itemIndex == itemCount) completeSession();
    return result;
  }

  uint16_t countWordsInBoxAtLeast(uint8_t minBox) const {
    return countWords([minBox](const WordState& word) { return word.box >= minBox; });
  }

  uint16_t countDueWords() const {
    return countWords([this](const WordState& word) { return isDue(word); });
  }

  uint16_t countUnansweredDueWords() const {
    uint16_t count = 0;
    for (uint16_t i = 0; i < vocabCount; ++i) {
      if (isDue(words[i]) && !firstAnsweredToday(i)) ++count;
    }
    return count;
  }

  uint16_t grantBonusFish(uint16_t amount) {
    const uint16_t before = pet.fish;
    pet.fish = addCapped<uint16_t>(before, amount);
    return pet.fish - before;
  }

  uint16_t countOverdueWords() const {
    return countWords([this](const WordState& word) { return word.box >= 1 && word.dueDay < day.studyDay; });
  }

  uint8_t dailyNewLimit() const {
    const uint16_t overdue = countOverdueWords();
    const uint8_t baseNew = std::max<uint8_t>(1, cfg.newPerDay);
    const int left = std::max<int>(0, cfg.newPerDay - newStudiedToday);
    if (overdue > baseNew * 9) return 0;
    return overdue > baseNew * 6 ? left / 2 : left;
  }

  uint16_t countWeakWords() const {
    return countWords([](const WordState& word) {
      return word.lapses > 0 || (word.box >= 1 && word.box <= 2);
    });
  }

  void migrateFromV1(uint16_t count, const uint8_t* oldMastery, const uint8_t* oldWrongs,
                     uint16_t lv, uint16_t exp, uint8_t hunger, uint8_t mood,
                     uint16_t coins, uint16_t totalCorrect, uint16_t bestCombo, uint8_t sound) {
    reset(count);
    pet.lv = lv;
    pet.exp = exp;
    pet.hunger = hunger;
    pet.mood = mood;
    pet.fish = coins;
    stat.answered = stat.correct = totalCorrect;
    stat.bestCombo = bestCombo;
    cfg.sound = sound;
    for (uint16_t i = 0; i < vocabCount; ++i) {
      const uint8_t mastery = oldMastery ? oldMastery[i] : 0;
      if (mastery > 0) {
        words[i].box = mastery >= 5 ? 3 : (mastery >= 3 ? 2 : 1);
        words[i].dueDay = day.studyDay + words[i].box - 1;
      }
      if (oldWrongs) words[i].lapses = std::min<uint8_t>(31, oldWrongs[i]);
    }
    // Preserve the hatch threshold used when converting legacy mastery.
    if (countWordsInBoxAtLeast(2) >= 10) pet.stage = 1;
  }

private:
  uint8_t combo_ = 0;
  bool goldenClaimed_ = false;
  uint16_t candidatesBuf_[WP_MAX_WORDS]{};
  uint8_t selectedBuf_[BITMAP_BYTES]{};

  static bool hasBit(const uint8_t* bits, uint16_t index) {
    return (bits[index / 8] & (1u << (index % 8))) != 0;
  }

  static void setBit(uint8_t* bits, uint16_t index) {
    bits[index / 8] |= 1u << (index % 8);
  }

  static void clearBit(uint8_t* bits, uint16_t index) {
    bits[index / 8] &= ~(1u << (index % 8));
  }

  template<class T>
  static T addCapped(T value, uint16_t increment) {
    const T max = std::numeric_limits<T>::max();
    return max - value < increment ? max : static_cast<T>(value + increment);
  }

  template<class T>
  static void shuffle(T* values, uint16_t size, uint32_t (*rng)()) {
    if (!rng) return;
    for (; size > 1; --size) std::swap(values[size - 1], values[rng() % size]);
  }

  template<class Predicate>
  uint16_t countWords(Predicate predicate) const {
    return static_cast<uint16_t>(std::count_if(words, words + vocabCount, predicate));
  }

  bool isDue(const WordState& word) const {
    return word.box >= 1 && word.dueDay <= day.studyDay;
  }

  bool isQueued(uint16_t wordIdx) const { return hasBit(queuedForQuizBits, wordIdx); }

  void startSession(Mode newMode, uint16_t count) {
    mode = newMode;
    vocabCount = std::min<uint16_t>(count, WP_MAX_WORDS);
    itemCount = itemIndex = 0;
    combo_ = 0;
    goldenClaimed_ = false;
    expeditionFinished = false;
    summary = {};
    weakFive = {};
  }

  void addItem(uint16_t wordIdx, uint8_t hp, bool isNew, bool due) {
    items[itemCount++] = {wordIdx, hp, hp, 0, isNew, due, !isNew, firstAnsweredToday(wordIdx),
                          false, false, false};
  }

  void completeSession() {
    if (mode == DAILY_EXPEDITION) {
      day.expToday = addCapped<uint8_t>(day.expToday, 1);
      claimGolden();
      day.dayFlags |= 1;
    }
    mode = IDLE;
    expeditionFinished = true;
  }

  void advanceStudyDay() {
    // Leave 0xFFFF available as the sentinel for an unstudied word.
    if (day.studyDay < 0xFFFE) ++day.studyDay;
    day.totalDays = addCapped<uint16_t>(day.totalDays, 1);
    day.expToday = 0;
    day.goldenLeft = 2;
    day.dayFlags = 0;
    day.uptimeSinceAdvanceS = 0;
    pet.hunger = pet.hunger > 30 ? pet.hunger - 30 : 0;
    std::fill_n(firstTodayBits, BITMAP_BYTES, 0);
    newStudiedToday = 0;
    if (mode == DAILY_EXPEDITION) cancelExpedition();
  }

  uint16_t dueIn(uint8_t days) const {
    return static_cast<uint16_t>(std::min<uint32_t>(0xFFFE, static_cast<uint32_t>(day.studyDay) + days));
  }

  void updateWord(uint16_t wordIdx, bool correct, QuestionType type, AnswerOutcome& result) {
    WordState& word = words[wordIdx];
    const uint8_t oldBox = word.box;
    word.hist = static_cast<uint8_t>((word.hist << 1) | correct);
    if (correct) {
      if (oldBox < 7 && (oldBox != 3 || type == Q_CN_TO_EN || type == Q_FILL_BLANK)) ++word.box;
      word.dueDay = dueIn(LEITNER_INTERVALS[word.box]);
      result.promoted = word.box > oldBox;
      if (result.promoted) ++summary.promoted;
      if (oldBox == 0) ++summary.newLearned;

    } else {
      word.box = oldBox > 2 ? oldBox - 2 : 1;
      word.dueDay = dueIn(oldBox == 0 ? 0 : 1);
      if (word.lapses < 31) ++word.lapses;
    }
  }

  void grantStudyReward(bool isNew, AnswerOutcome& result) {
    claimGolden();
    result.expGained = isNew ? 20 : 12;
    uint32_t remaining = static_cast<uint32_t>(pet.exp) + result.expGained;
    while (pet.lv < std::numeric_limits<uint16_t>::max()) {
      const uint16_t needed = expForNextLevel(static_cast<uint8_t>(std::min<uint16_t>(255, pet.lv)));
      if (remaining < needed) break;
      remaining -= needed;
      ++pet.lv;
      if (pet.lv % 5 == 0) result.fishGained += grantBonusFish(10);
    }
    pet.exp = static_cast<uint16_t>(std::min<uint32_t>(remaining, std::numeric_limits<uint16_t>::max()));
  }

  void claimGolden() {
    if (summary.wasGolden && !goldenClaimed_) {
      // Preserve the golden expedition presentation and daily charge.
      --day.goldenLeft;
      goldenClaimed_ = true;
    }
  }
};
