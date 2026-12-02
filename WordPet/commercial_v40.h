#pragma once

#include <cstdint>

#ifdef ARDUINO
#include <Preferences.h>
#endif

namespace wp_commercial {

inline constexpr uint8_t FTUE_DONE = 1u << 0;
inline constexpr uint8_t FOCUS_MODE = 1u << 1;
inline constexpr const char* PET_NAMES[] = {"小喵", "糯米", "泡芙", "橘子", "豆包", "星宝"};
inline constexpr uint8_t PET_NAME_COUNT = sizeof(PET_NAMES) / sizeof(PET_NAMES[0]);
inline constexpr uint8_t NEW_PER_DAY[] = {5, 10, 15, 20};
inline constexpr uint8_t PACE_COUNT = sizeof(NEW_PER_DAY) / sizeof(NEW_PER_DAY[0]);
inline constexpr uint32_t CONFIRM_HOLD_MS = 1500;

struct __attribute__((packed)) ConfigSaveV40 {
  uint8_t ver = 1;
  uint8_t flags = 0;
  uint8_t petNameId = 0;
  uint8_t reserved[21]{};
};
static_assert(sizeof(ConfigSaveV40) == 24, "c40 save layout changed");

inline constexpr bool validConfig(const ConfigSaveV40& config) {
  return config.ver == 1 && !(config.flags & ~(FTUE_DONE | FOCUS_MODE)) &&
         config.petNameId < PET_NAME_COUNT;
}

inline constexpr ConfigSaveV40 initialConfig(bool loadedExisting, uint32_t answered) {
  ConfigSaveV40 config{};
  if (loadedExisting || answered > 0) config.flags = FTUE_DONE;
  return config;
}

#ifdef ARDUINO
inline bool loadConfig(ConfigSaveV40& config) {
  Preferences prefs;
  ConfigSaveV40 saved;
  if (!prefs.begin("wp2", true) || prefs.getBytesLength("c40") != sizeof(saved) ||
      prefs.getBytes("c40", &saved, sizeof(saved)) != sizeof(saved) || !validConfig(saved)) return false;
  config = saved;
  return true;
}

inline bool saveConfig(const ConfigSaveV40& config) {
  Preferences prefs;
  return validConfig(config) && prefs.begin("wp2", false) &&
         prefs.putBytes("c40", &config, sizeof(config)) == sizeof(config);
}
#endif

struct BookPlanEstimate {
  uint16_t unseen = 0;
  uint16_t due = 0;
  uint16_t learningDays = 0;
  bool pausedForReview = false;
};

inline constexpr BookPlanEstimate estimateBookPlan(uint16_t vocabCount, uint16_t seenCount,
                                                   uint16_t dueCount, uint8_t dailyNewLimit,
                                                   uint8_t configuredNewPerDay) {
  BookPlanEstimate plan{};
  plan.unseen = seenCount < vocabCount ? vocabCount - seenCount : 0;
  plan.due = dueCount;
  plan.pausedForReview = dailyNewLimit == 0 && plan.unseen > 0;
  if (plan.unseen && !plan.pausedForReview) {
    const uint32_t pace = configuredNewPerDay ? configuredNewPerDay : 1;
    plan.learningDays = (plan.unseen + pace - 1) / pace;
  }
  return plan;
}

enum PracticeItem : uint8_t {
  FLASHCARDS, WEAK_FIVE, FREE_PRACTICE, WEEKLY_BOSS, TRUE_FALSE, SYLLABLES, MULTIPLAYER,
  PRACTICE_COUNT
};

inline constexpr uint8_t practiceCount(bool focus) {
  return focus ? static_cast<uint8_t>(FREE_PRACTICE + 1) : static_cast<uint8_t>(PRACTICE_COUNT);
}

inline constexpr PracticeItem practiceItem(uint8_t row, bool focus) {
  return row < practiceCount(focus) ? static_cast<PracticeItem>(row) : PRACTICE_COUNT;
}

enum SettingItem : uint8_t {
  SOUND, SWITCH_BOOK, NEW_WORDS, STUDY_MODE, COMPANION, DESK_CLOCK, LIGHT_TOUCH, RECALL,
  ABOUT, RESET, SETTINGS_COUNT
};
static_assert(SWITCH_BOOK == 1, "home B, Down, A must select the book switch");

class ResetConfirmation {
public:
  bool selected() const { return selected_; }

  void select(bool confirm) {
    selected_ = confirm;
    holding_ = false;
  }

  uint32_t heldMs(uint32_t now) const { return holding_ ? now - startedAt_ : 0; }

  bool update(bool down, bool pressed, uint32_t now) {
    if (!selected_ || !down) holding_ = false;
    else if (pressed) {
      holding_ = true;
      startedAt_ = now;
    }
    if (!holding_ || heldMs(now) < CONFIRM_HOLD_MS) return false;
    select(false);
    return true;
  }

private:
  bool selected_ = false;
  bool holding_ = false;
  uint32_t startedAt_ = 0;
};

} // namespace wp_commercial
