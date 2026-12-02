#pragma once

#include <cstdint>

struct FlowCrit {
  static constexpr uint32_t FAST_MS = 1600;

  static constexpr bool isFastCrit(bool isNew, bool recallHiddenUsed, uint32_t answerMs) {
    return !isNew && !recallHiddenUsed && answerMs < FAST_MS;
  }
};

enum RoundCharm : uint8_t { CHARM_NONE = 0, CHARM_BOLT, CHARM_STEADY, CHARM_LUCKY, CHARM_TRIAL };

struct CharmText {
  const char* name;
  const char* description;
  const char* detail;
};

inline constexpr CharmText CHARM_TEXT[] = {
  {"", "", ""},
  {"闪电符", "快答<2秒", "连击+1"},
  {"稳心符", "1次护盾", "保连击"},
  {"寻宝符", "对第8题", "心情+3"},
  {"极速试炼", "全对", "金S印"},
};

inline void drawCharmChoices(uint32_t seed, RoundCharm out[3]) {
  RoundCharm pool[] = {CHARM_BOLT, CHARM_STEADY, CHARM_LUCKY, CHARM_TRIAL};
  for (uint32_t i = 0; i < 3; ++i) {
    seed = seed * 1664525u + 1013904223u;
    const uint32_t index = i + (seed >> 16) % (4 - i);
    out[i] = pool[index];
    pool[index] = pool[i];
  }
}

struct RoundCharmState {
  RoundCharm charm = CHARM_NONE;

  constexpr uint8_t comboBonus(bool correct, uint32_t answerMs) const {
    return charm == CHARM_BOLT && correct && answerMs < 2000 ? 1 : 0;
  }

  bool shieldMistake(bool correct) {
    if (charm != CHARM_STEADY || correct || shieldUsed) return false;
    shieldUsed = true;
    return true;
  }

  constexpr bool luckyReward(bool correct, uint16_t answered) const {
    return charm == CHARM_LUCKY && correct && answered == 8;
  }

private:
  bool shieldUsed = false;
};

enum SummaryGrade : uint8_t { GRADE_B = 0, GRADE_A, GRADE_S };

inline constexpr SummaryGrade computeGrade(uint16_t answered, uint16_t correct, uint16_t fastCrits,
                                           uint32_t avgMs, bool trialCharm) {
  if (answered >= 5 && correct == answered && (trialCharm || fastCrits >= 3 || avgMs <= 3000)) return GRADE_S;
  if (answered && uint32_t{correct} * 100 >= uint32_t{answered} * 90) return GRADE_A;
  return GRADE_B;
}

struct NemesisFinder {
  template <typename Word>
  static uint16_t find(const Word* words, uint16_t count) {
    uint16_t best = UINT16_MAX;
    uint8_t bestLapses = 0;
    uint8_t fewestHits = 5;
    for (uint16_t i = 0; i < count; ++i) {
      const auto& word = words[i];
      if (!word.box || word.lapses < 3 || word.lapses < bestLapses) continue;
      uint8_t hits = 0;
      for (uint8_t hist = word.hist & 0x0F; hist; hist >>= 1) hits += hist & 1;
      if (word.lapses == bestLapses && hits >= fewestHits) continue;
      best = i;
      bestLapses = word.lapses;
      fewestHits = hits;
    }
    return best;
  }
};

struct IslandInfo {
  uint8_t islandNo, totalIslands, progressInIsland, needForNext;
  const char* name;
};

struct IslandProgress {
  static constexpr uint8_t WORDS_PER_ISLAND = 50;
  inline static constexpr const char* NAMES[] = {
    "启程草地", "微风原野", "晨露森林", "星光海湾", "琥珀沙丘", "云端灯塔",
    "极光雪原", "翡翠峡谷", "彩虹港口", "月影古城", "龙息火山", "星海之巅",
  };

  static constexpr const char* name(uint8_t islandNo) {
    return NAMES[(islandNo - 1u) % 12u];
  }

  static constexpr uint8_t litCount(uint16_t mastered) {
    return static_cast<uint8_t>(mastered / WORDS_PER_ISLAND);
  }

  // WordPet books hold at most 1024 words, which fits the uint8_t island numbers.
  static constexpr IslandInfo calculate(uint16_t mastered, uint16_t vocabCount) {
    if (mastered > vocabCount) mastered = vocabCount;
    const uint8_t total = vocabCount ? (vocabCount + WORDS_PER_ISLAND - 1) / WORDS_PER_ISLAND : 1;
    const uint8_t lit = litCount(mastered);
    const uint8_t island = lit < total ? lit + 1 : total;
    const uint8_t progress = mastered - (island - 1) * WORDS_PER_ISLAND;
    return {island, total, progress, static_cast<uint8_t>(WORDS_PER_ISLAND - progress), name(island)};
  }
};

struct FlowTiming {
  static constexpr uint32_t STAMP_MS = 650;
  static constexpr uint32_t FEVER_SKIP_MS = 160;
  static constexpr uint32_t FEVER_AUTO_MS = 340;
  static constexpr uint32_t CORRECT_AUTO_MS = 520;
  static constexpr uint32_t WRONG_AUTO_MS = 1250;

  static constexpr bool advanceAnswer(bool correct, bool fever, uint32_t elapsed,
                                      bool pressedA, bool pressedDirection) {
    if (correct && fever) {
      return elapsed >= FEVER_AUTO_MS || (elapsed >= FEVER_SKIP_MS && (pressedA || pressedDirection));
    }
    return elapsed >= (correct ? CORRECT_AUTO_MS : WRONG_AUTO_MS) || pressedA;
  }
};
