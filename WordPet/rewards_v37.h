#pragma once

#include "growth_v36.h"

struct __attribute__((packed)) RewardSaveV37 {
  uint8_t ver = 1, flags = 0;
  uint16_t day = 0;
  uint8_t dailyBits = 0, feverGpToday = 0, giftPity = 0;
  uint16_t lastShopBoxDay = 0, treasureOwned = 0;
  uint8_t shards = 0, dust = 0, boxesPending = 0;
  uint8_t skinOwned = 1, skinEquipped = 0;
  uint16_t badgeBits = 0, boxesOpened = 0;
  uint8_t reserved[9]{};
  uint8_t reservedTail = 0; // Explicit final byte of the 30-byte wire format.
};
static_assert(sizeof(RewardSaveV37) == 30, "r37 save layout changed");

namespace wp_rewards {

constexpr uint8_t BACKFILLED = 1, MILK_SHIELD_PENDING = 2, CAKE_BUFF_PENDING = 4;
constexpr uint8_t LIGHT_TOUCH_OFF = 1 << 3;
constexpr uint8_t RECALL_MODE_ON = 1 << 4;
constexpr uint8_t TREASURE_FIRST = 1, TREASURE_SECOND = 2, GIFT_CHECKED = 4, CAKE_USED = 8;
constexpr uint16_t ALL_TREASURES = 0xFFFF, NO_WORD = UINT16_MAX;

inline bool validSave(const RewardSaveV37& r) {
  // Flags are extensible and do not change the save layout.
  return r.ver == 1 && r.skinEquipped < 7 && (r.skinOwned & (1u << r.skinEquipped)) &&
         r.shards < 6 && r.dust < 5 && r.boxesPending <= 20 && r.feverGpToday <= 5 &&
         r.giftPity <= 6;
}

inline bool rollDay(RewardSaveV37& r, uint16_t day) {
  if (r.day == day) return false;
  r.day = day;
  r.dailyBits = r.feverGpToday = 0;
  return true;
}

inline uint8_t grantBox(RewardSaveV37& r, WordPetEngine& engine, GrowthSaveV36& growth) {
  if (r.treasureOwned == ALL_TREASURES) return wp_growth::grantDailyFish(engine, growth, 2);
  if (r.boxesPending < 20) ++r.boxesPending;
  return 0;
}

inline uint8_t addShard(RewardSaveV37& r, WordPetEngine& engine, GrowthSaveV36& growth) {
  if (++r.shards < 6) return 0;
  r.shards = 0;
  return grantBox(r, engine, growth);
}

inline bool shopBoxAvailable(const RewardSaveV37& r, uint16_t day) {
  return r.treasureOwned != ALL_TREASURES && r.boxesPending < 20 &&
         (!r.lastShopBoxDay || uint32_t{day} >= uint32_t{r.lastShopBoxDay} + 3);
}

inline bool buyBox(RewardSaveV37& r, WordPetEngine& engine, GrowthSaveV36& growth) {
  if (engine.pet.fish < 40 || !shopBoxAvailable(r, engine.day.studyDay)) return false;
  engine.pet.fish -= 40;
  r.lastShopBoxDay = engine.day.studyDay;
  grantBox(r, engine, growth);
  return true;
}

struct BoxResult {
  enum Kind : uint8_t { NONE, NEW_TREASURE, DUST, PITY, FISH };
  Kind kind = NONE;
  uint8_t treasure = 0, amount = 0;
};

inline uint8_t unownedTreasure(uint16_t owned, uint32_t roll) {
  unsigned rank = roll % (16 - __builtin_popcount(owned));
  for (uint8_t i = 0; i < 16; ++i) {
    if (!(owned & (1u << i)) && rank-- == 0) return i;
  }
  return 0;
}

inline BoxResult openBox(RewardSaveV37& r, WordPetEngine& engine, GrowthSaveV36& growth,
                         uint32_t (*rng)()) {
  if (!r.boxesPending) return {};
  --r.boxesPending;
  const bool guaranteed = r.boxesOpened < 3;
  if (r.boxesOpened < UINT16_MAX) ++r.boxesOpened;
  if (r.treasureOwned == ALL_TREASURES) return {BoxResult::FISH, 0, grantBox(r, engine, growth)};
  const uint32_t tier = rng() % 100;
  const uint8_t dust = tier < 60 ? 1 : tier < 90 ? 2 : 3;
  uint8_t item = dust == 1 ? rng() % 10 : dust == 2 ? 10 + rng() % 4 : 14 + rng() % 2;
  if (!(r.treasureOwned & (1u << item))) {
    r.treasureOwned |= 1u << item;
    return {BoxResult::NEW_TREASURE, item};
  }
  if (!guaranteed) {
    r.dust += dust;
    if (r.dust < 5) return {BoxResult::DUST, item, dust};
    r.dust -= 5;
  }
  item = unownedTreasure(r.treasureOwned, rng());
  r.treasureOwned |= 1u << item;
  return {guaranteed ? BoxResult::NEW_TREASURE : BoxResult::PITY, item};
}

struct TreasureTargets {
  uint16_t first = NO_WORD, second = NO_WORD;

  uint8_t at(uint16_t index, uint8_t dailyBits) const {
    if (index == first && !(dailyBits & TREASURE_FIRST)) return TREASURE_FIRST;
    if (index == second && !(dailyBits & TREASURE_SECOND)) return TREASURE_SECOND;
    return 0;
  }
};

inline TreasureTargets pickTargets(const RewardSaveV37& r, const WordPetEngine& engine, bool cake) {
  const bool first = !(r.dailyBits & TREASURE_FIRST);
  const bool second = cake && !(r.dailyBits & TREASURE_SECOND);
  TreasureTargets targets;
  if (!first && !second) return targets;
  uint16_t count = 0;
  for (uint16_t i = 0; i < engine.itemCount; ++i) count += engine.canPromoteItem(i);
  if (!count) return targets;

  uint32_t hash = (uint32_t{engine.day.studyDay} << 8) | engine.day.expToday;
  hash ^= hash >> 16;
  hash *= 0x7feb352du;
  hash ^= hash >> 15;
  const uint16_t rank = hash % count;
  uint16_t seen = 0;
  for (uint16_t i = 0; i < engine.itemCount; ++i) {
    if (!engine.canPromoteItem(i)) continue;
    if (seen == rank) {
      if (first) targets.first = i;
      else targets.second = i;
    } else if (first && second && seen == (rank + 1) % count) {
      targets.second = i;
    }
    ++seen;
  }
  return targets;
}

inline uint8_t settleTreasure(RewardSaveV37& r, uint8_t bit, bool promoted,
                             WordPetEngine& engine, GrowthSaveV36& growth) {
  if (!bit || (r.dailyBits & bit)) return 0;
  r.dailyBits |= bit;
  if (!promoted) return 0;
  if (r.treasureOwned == ALL_TREASURES) return wp_growth::grantDailyFish(engine, growth, 2);
  return addShard(r, engine, growth);
}

inline bool feverPromotion(RewardSaveV37& r, bool alreadyInFever, bool promoted) {
  if (!alreadyInFever || !promoted || r.feverGpToday >= 5) return false;
  ++r.feverGpToday;
  return true;
}

struct RoundBuff {
  bool milk = false, cake = false;
  bool shieldMistake(bool correct) {
    if (correct || !milk) return false;
    milk = false;
    return true;
  }
};

inline bool queueSnack(RewardSaveV37& r, GrowthSaveV36& growth, uint8_t snack) {
  if (snack == 3 && (r.dailyBits & CAKE_USED)) return false;
  if (snack == 3) {
    r.flags = (r.flags & ~MILK_SHIELD_PENDING) | CAKE_BUFF_PENDING;
    growth.snackCombo = 3;
  } else if (!(r.flags & CAKE_BUFF_PENDING)) {
    if (snack == 2) r.flags |= MILK_SHIELD_PENDING;
    growth.snackCombo = std::max<uint8_t>(growth.snackCombo, 2);
  }
  return true;
}

inline RoundBuff consumeSnack(RewardSaveV37& r, GrowthSaveV36& growth, WordPetEngine& engine) {
  engine.seedCombo(growth.snackCombo);
  growth.snackCombo = 0;
  RoundBuff buff{bool(r.flags & MILK_SHIELD_PENDING),
                 bool((r.flags & CAKE_BUFF_PENDING) && !(r.dailyBits & CAKE_USED))};
  if (buff.cake) r.dailyBits |= CAKE_USED;
  r.flags &= ~(MILK_SHIELD_PENDING | CAKE_BUFF_PENDING);
  return buff;
}

inline uint8_t unlockBadges(RewardSaveV37& r, WordPetEngine& engine, GrowthSaveV36& growth,
                            uint8_t bossWins, uint16_t sprintScore) {
  const bool earned[] = {
    engine.pet.stage >= 1, engine.pet.stage >= 2, engine.pet.stage >= 3,
    engine.stat.bestCombo >= 10, engine.stat.bestCombo >= 30,
    engine.stat.monstersDefeated >= 100, engine.stat.monstersDefeated >= 1000,
    engine.stat.answered >= 1000, growth.bestPerfectStreak >= 7,
    growth.companionDays >= 30, growth.companionDays >= 100, growth.shinyAnnounced >= 20,
    growth.legendaryAnnounced >= 10, bossWins >= 4, sprintScore >= 30,
    r.treasureOwned == ALL_TREASURES
  };
  uint8_t newlyEarned = 0;
  for (unsigned i = 0; i < 16; ++i) {
    const uint16_t mask = 1u << i;
    if (earned[i] && !(r.badgeBits & mask)) {
      r.badgeBits |= mask;
      ++newlyEarned;
      // A completed collection converts future boxes to fish. Backfill grants no fish.
      if (!(r.flags & BACKFILLED) && r.treasureOwned == ALL_TREASURES) {
        r.shards = (r.shards + 1) % 6;
      } else {
        addShard(r, engine, growth);
      }
    }
  }
  return newlyEarned;
}

inline void unlockSkins(RewardSaveV37& r, uint16_t companionDays) {
  const int badges = __builtin_popcount(r.badgeBits);
  if (companionDays >= 7) r.skinOwned |= 1u << 1;
  if (badges >= 4) r.skinOwned |= 1u << 2;
  if (__builtin_popcount(r.treasureOwned) >= 8) r.skinOwned |= 1u << 3;
  if (badges >= 8) r.skinOwned |= 1u << 4;
  if (r.treasureOwned == ALL_TREASURES) r.skinOwned |= 1u << 6;
}

inline bool equipSkin(RewardSaveV37& r, WordPetEngine& engine, uint8_t skin) {
  if (skin >= 7) return false;
  if (!(r.skinOwned & (1u << skin))) {
    if (skin != 5 || engine.day.studyDay < 30 || engine.pet.fish < 120) return false;
    engine.pet.fish -= 120;
    r.skinOwned |= 1u << skin;
  }
  r.skinEquipped = skin;
  return true;
}

enum Gift : uint8_t { NO_GIFT, GIFT_FISH, GIFT_SHARD, GIFT_WORDS };

inline Gift checkGift(RewardSaveV37& r, uint32_t chance, uint32_t contents) {
  if (r.dailyBits & GIFT_CHECKED) return NO_GIFT;
  r.dailyBits |= GIFT_CHECKED;
  if (chance % 100 >= 10 && r.giftPity < 6) {
    ++r.giftPity;
    return NO_GIFT;
  }
  r.giftPity = 0;
  contents %= 100;
  return contents < 50 ? GIFT_FISH : contents < 80 ? GIFT_SHARD : GIFT_WORDS;
}

#ifdef ARDUINO
inline bool loadRewards(RewardSaveV37& r) {
  Preferences prefs;
  RewardSaveV37 saved;
  if (!prefs.begin("wp2", true) || prefs.getBytesLength("r37") != sizeof(saved) ||
      prefs.getBytes("r37", &saved, sizeof(saved)) != sizeof(saved) || !validSave(saved)) return false;
  r = saved;
  return true;
}

inline bool saveRewards(const RewardSaveV37& r) {
  Preferences prefs;
  return prefs.begin("wp2", false) && prefs.putBytes("r37", &r, sizeof(r)) == sizeof(r);
}
#endif

} // namespace wp_rewards
