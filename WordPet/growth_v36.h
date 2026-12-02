#pragma once

#include "wordpet_engine.h"

#ifdef ARDUINO
#include <Preferences.h>
#endif

struct __attribute__((packed)) GrowthSaveV36 {
  uint8_t ver = 1, flags = 0;
  uint32_t gp = 0;
  uint16_t companionDays = 0, lastCompanionDay = 0;
  uint16_t questDay = 0;
  uint8_t questId[3]{}, questProg[3]{}, questBits = 0;
  uint16_t perfectStreak = 0, bestPerfectStreak = 0;
  uint16_t accessoryOwned = 0;
  uint8_t equipped[2]{}; // One-based accessory IDs; zero is an empty slot.
  uint8_t snackCombo = 0, fishToday = 0;
  uint32_t plaqueLevel = 0;
  uint64_t plaquePaid = 0;
  uint16_t shinyAnnounced = 0, legendaryAnnounced = 0;
  uint16_t starBits = 0, fishVault = 0;
  uint32_t festivalCalDay = 0;
  uint16_t questCards[3]{};
  uint8_t reserved[8]{};
};
static_assert(sizeof(GrowthSaveV36) == 67, "g35 save layout changed");

namespace wp_growth {

constexpr uint8_t MIGRATED = 1;
constexpr uint8_t PENDING_VAULT_MIGRATION = 2;
constexpr uint8_t DAILY_FISH_CAP = 30;
constexpr uint8_t MAX_SHIELDS = 2;
constexpr uint8_t GP_BY_BOX[] = {0, 1, 2, 3, 5, 8, 12, 20};

inline uint8_t cumGpForBox(uint8_t box) {
  constexpr uint8_t cumulative[] = {0, 1, 3, 6, 11, 19, 31, 51};
  return box < 8 ? cumulative[box] : 0;
}

inline uint8_t addPromotion(GrowthSaveV36& growth, uint8_t oldBox, uint8_t newBox) {
  if (newBox <= oldBox || newBox > 7) return 0;
  const uint8_t earned = std::min<uint32_t>(GP_BY_BOX[newBox], UINT32_MAX - growth.gp);
  growth.gp += earned;
  return earned;
}

inline uint8_t computeStageFromGp(const GrowthSaveV36& growth, uint8_t stage, uint16_t completedDay = 0) {
  if (!stage && growth.gp >= 3 && (growth.companionDays >= 2 || completedDay >= 2)) stage = 1;
  if (stage && growth.gp >= 4000) return std::max<uint8_t>(stage, 3);
  if (stage && growth.gp >= 800) return std::max<uint8_t>(stage, 2);
  return stage;
}

inline uint8_t evaluateStage(WordPetEngine& engine, const GrowthSaveV36& growth) {
  return engine.pet.stage = computeStageFromGp(growth, engine.pet.stage, growth.lastCompanionDay);
}

inline uint8_t eggProgress(const GrowthSaveV36& growth, uint16_t learned = 0) {
  if (growth.lastCompanionDay || growth.companionDays) return 90;
  if (growth.gp >= 5 || learned >= 5) return 60;
  if (growth.gp || learned) return 30;
  return 0;
}

enum QuestId : uint8_t {
  ROUND, COMBO, ACCURACY, REVENGE, FILL, QUICK, PET, SNACK, MINI, CARD, CODEX
};
constexpr uint8_t QUEST_TARGET[] = {1, 5, 1, 2, 3, 5, 1, 1, 1, 3, 1};

inline bool validSave(const GrowthSaveV36& growth) {
  return growth.ver == 1 && growth.questId[0] == ROUND &&
         (!growth.questDay || (growth.questId[1] >= COMBO && growth.questId[1] <= QUICK &&
                               growth.questId[2] >= PET && growth.questId[2] <= CODEX)) &&
         growth.questBits <= 7 && growth.fishToday <= DAILY_FISH_CAP &&
         growth.equipped[0] <= 12 && growth.equipped[1] <= 12 && growth.snackCombo <= 3 &&
         growth.plaquePaid < 100u + uint64_t{growth.plaqueLevel} * 50u;
}

inline uint8_t grantDailyFish(WordPetEngine& engine, GrowthSaveV36& growth, uint16_t amount) {
  const uint8_t room = DAILY_FISH_CAP - std::min<uint8_t>(DAILY_FISH_CAP, growth.fishToday);
  const uint8_t granted = engine.grantBonusFish(std::min<uint16_t>(room, amount));
  growth.fishToday += granted;
  return granted;
}

inline void rollQuests(GrowthSaveV36& growth, uint16_t day, uint8_t& shields) {
  if (growth.questDay == day) return;
  if (growth.questDay && growth.lastCompanionDay == growth.questDay &&
      growth.questBits != 7 && growth.perfectStreak) {
    if (shields) --shields;
    else growth.perfectStreak /= 2;
  }
  growth.questDay = day;
  growth.questId[0] = ROUND;
  const uint32_t draw = uint32_t{day} * 2654435761u;
  growth.questId[1] = COMBO + (draw >> 8) % 5;
  growth.questId[2] = PET + (draw >> 19) % 5;
  for (auto& progress : growth.questProg) progress = 0;
  growth.questBits = growth.fishToday = 0;
}

enum QuestResult : uint8_t { NO_CHANGE, PROGRESS, COMPLETE, PERFECT };

inline QuestResult progressQuest(WordPetEngine& engine, GrowthSaveV36& growth, uint8_t& shields,
                                 QuestId id, uint8_t amount = 1, bool useMax = false) {
  for (uint8_t i = 0; i < 3; ++i) {
    const uint8_t bit = 1u << i;
    if (growth.questId[i] != id || (growth.questBits & bit)) continue;
    const uint8_t target = QUEST_TARGET[id];
    const uint8_t before = growth.questProg[i];
    growth.questProg[i] = std::min<unsigned>(target, useMax ? std::max(before, amount) : before + amount);
    if (growth.questProg[i] < target) return growth.questProg[i] == before ? NO_CHANGE : PROGRESS;
    growth.questBits |= bit;
    grantDailyFish(engine, growth, 2);
    if (growth.questBits != 7) return COMPLETE;
    grantDailyFish(engine, growth, 3);
    if (growth.perfectStreak < UINT16_MAX) {
      ++growth.perfectStreak;
      if (growth.perfectStreak % 7 == 0 && shields < MAX_SHIELDS) ++shields;
    }
    growth.bestPerfectStreak = std::max<uint16_t>(+growth.bestPerfectStreak, +growth.perfectStreak);
    return PERFECT;
  }
  return NO_CHANGE;
}

struct Accessory {
  const char* name;
  uint8_t day, slot, price;
};
constexpr Accessory ACCESSORIES[] = {
  {"红领结", 3, 1, 0}, {"星星发卡", 5, 0, 0}, {"黑框镜", 10, 0, 0},
  {"英雄披风", 14, 1, 0}, {"小皇冠", 21, 0, 0}, {"侦探帽", 30, 0, 0},
  {"红围巾", 45, 1, 0}, {"天使光环", 60, 0, 0},
  {"铃铛项圈", 14, 1, 35}, {"蝴蝶结", 14, 0, 45},
  {"博士帽", 21, 0, 60}, {"星辰翅膀", 21, 1, 80},
};
constexpr uint8_t ACCESSORY_COUNT = sizeof(ACCESSORIES) / sizeof(ACCESSORIES[0]);

inline const char* companionTitle(uint16_t days) {
  if (days >= 90) return "词海星旅";
  if (days >= 30) return "坚持一个月";
  if (days >= 7) return "初露锋芒";
  return "";
}

inline void unlockMilestones(GrowthSaveV36& growth) {
  for (uint8_t i = 0; i < ACCESSORY_COUNT; ++i) {
    if (!ACCESSORIES[i].price && growth.companionDays >= ACCESSORIES[i].day) growth.accessoryOwned |= 1u << i;
  }
}

inline uint8_t completeRound(WordPetEngine& engine, GrowthSaveV36& growth) {
  if (growth.lastCompanionDay != engine.day.studyDay) {
    growth.lastCompanionDay = engine.day.studyDay;
    if (growth.companionDays < UINT16_MAX) ++growth.companionDays;
    unlockMilestones(growth);
  }
  return grantDailyFish(engine, growth, engine.day.expToday == 1 ? 6 : engine.day.expToday == 2 ? 3 : 1);
}

inline bool wearAccessory(WordPetEngine& engine, GrowthSaveV36& growth, uint8_t index) {
  if (index >= ACCESSORY_COUNT) return false;
  const Accessory& item = ACCESSORIES[index];
  const uint16_t bit = 1u << index;
  if (!(growth.accessoryOwned & bit)) {
    if (!item.price || growth.companionDays < item.day || engine.pet.fish < item.price) return false;
    engine.pet.fish -= item.price;
    growth.accessoryOwned |= bit;
  }
  uint8_t& worn = growth.equipped[item.slot];
  worn = worn == index + 1 ? 0 : index + 1;
  return true;
}

inline uint64_t plaquePrice(uint32_t level) { return 100u + uint64_t{level} * 50u; }

inline bool upgradePlaque(WordPetEngine& engine, GrowthSaveV36& growth) {
  if (growth.plaqueLevel == UINT32_MAX) return false;
  const uint64_t price = plaquePrice(growth.plaqueLevel);
  const uint64_t remaining = price - growth.plaquePaid;
  if (!engine.pet.fish || (price <= UINT16_MAX && engine.pet.fish < remaining)) return false;
  // Prices above the wallet limit accept installments.
  const uint16_t paid = std::min<uint64_t>(remaining, engine.pet.fish);
  engine.pet.fish -= paid;
  growth.plaquePaid += paid;
  if (growth.plaquePaid == price) {
    growth.plaquePaid = 0;
    ++growth.plaqueLevel;
  }
  return true;
}

struct ShelfStats {
  uint32_t gp = 0;
  uint16_t seen = 0, learned = 0, box2 = 0, box4 = 0, box5 = 0, rare = 0, legendary = 0;

  void count(uint8_t box, bool lapsed, bool correctBefore) {
    gp += cumGpForBox(box);
    seen += box || lapsed;
    learned += correctBefore || box >= 2;
    box2 += box >= 2;
    box4 += box >= 4;
    box5 += box >= 5;
    rare += box >= 6;
    legendary += box == 7;
  }

  uint8_t stars(uint16_t count) const {
    if (!count) return 0;
    return (seen == count ? 1 : 0) |
           (uint32_t{box5} * 100 >= uint32_t{count} * 60 ? 2 : 0) |
           (uint32_t{rare} * 100 >= uint32_t{count} * 90 ? 4 : 0);
  }
};

inline void updateStars(GrowthSaveV36& growth, uint8_t slot, uint8_t stars) {
  const uint8_t shift = slot * 3;
  growth.starBits = (growth.starBits & ~(7u << shift)) | ((stars & 7u) << shift);
}

inline uint8_t monsterRarity(uint8_t box) { return box >= 6 ? box - 5 : 0; }

inline void migrate(WordPetEngine& engine, GrowthSaveV36& growth, uint32_t gp, uint16_t rare, uint16_t legendary, bool existing = true) {
  if (growth.flags & MIGRATED) return;
  growth.gp = gp;
  growth.shinyAnnounced = rare;
  growth.legendaryAnnounced = legendary;
  growth.companionDays = existing ? std::max<uint16_t>(engine.day.totalDays, gp > 0 ? 1 : 0) : 0;
  if (engine.day.expToday) {
    growth.lastCompanionDay = engine.day.studyDay;
  }
  unlockMilestones(growth);
  if (engine.pet.fish > 150) {
    growth.fishVault = engine.pet.fish - 150;
    engine.pet.fish = 150;
    growth.flags |= PENDING_VAULT_MIGRATION;
  }
  evaluateStage(engine, growth);
  growth.flags |= MIGRATED;
}

inline bool recoverVaultMigration(WordPetEngine& engine, GrowthSaveV36& growth) {
  if (!(growth.flags & PENDING_VAULT_MIGRATION)) return false;
  if (engine.pet.fish == uint32_t{growth.fishVault} + 150) engine.pet.fish = 150;
  return true;
}

inline uint8_t releaseVault(WordPetEngine& engine, GrowthSaveV36& growth) {
  const uint8_t released = engine.grantBonusFish(std::min<uint16_t>(10, growth.fishVault));
  growth.fishVault -= released;
  return released;
}

#ifdef ARDUINO
inline bool loadGrowth(GrowthSaveV36& growth) {
  Preferences prefs;
  GrowthSaveV36 saved;
  if (!prefs.begin("wp2", true) ||
      prefs.getBytesLength("g35") != sizeof(saved) ||
      prefs.getBytes("g35", &saved, sizeof(saved)) != sizeof(saved) || !validSave(saved)) return false;
  growth = saved;
  return true;
}

inline bool saveGrowth(const GrowthSaveV36& growth) {
  Preferences prefs;
  return prefs.begin("wp2", false) && prefs.putBytes("g35", &growth, sizeof(growth)) == sizeof(growth);
}
#endif

} // namespace wp_growth
