#include "study_v38.h"
#include "rewards_v37.h"

#include <cassert>
#include <cstddef>
#include <cstring>
#include <limits>

namespace {

uint32_t zeroRng() { return 0; }

void testWeakFiveRanking() {
  WordPetEngine engine;
  engine.reset(9);
  engine.day.studyDay = 10;
  engine.words[0] = {10, 0, 31, 0x00}; // Unlearned.
  engine.words[1] = {11, 1, 31, 0x00}; // Future, despite the worst history.
  engine.words[2] = {10, 4, 2, 0x0C};
  engine.words[3] = {10, 2, 2, 0x0C};
  engine.words[4] = {10, 1, 1, 0x0C};
  engine.words[5] = {10, 1, 30, 0x0F}; // Lapses qualify despite four recent hits.
  engine.words[6] = {10, 7, 0, 0xF8}; // Three low-bit misses qualify without lapses.
  engine.words[7] = {10, 2, 0, 0xFF}; // Clean history and no lapses.
  engine.words[8] = {9, 1, 31, 0x0E}; // Older due date does not outrank recent misses.

  assert(engine.startWeakFiveChallenge(9, zeroRng) == 5);
  assert(engine.mode == WordPetEngine::WEAK_FIVE);
  assert(engine.weakFive.total == 5 && engine.weakFive.independentHits == 0);
  const uint16_t expected[] = {6, 3, 2, 4, 8};
  for (uint16_t i = 0; i < 5; ++i) assert(engine.items[i].wordIdx == expected[i]);

  assert(engine.startWeakFiveChallenge(2, nullptr) == 1);
  assert(engine.currentItem()->wordIdx == 1);
  assert(engine.startWeakFiveChallenge(1, nullptr) == 0);
  assert(engine.mode == WordPetEngine::IDLE && !engine.currentItem() && !engine.weakFive.total);
}

void testWeakFiveRetry() {
  WordPetEngine engine;
  engine.reset(5);
  for (auto& word : engine.words) word = {1, 1, 1, 0x0E};
  assert(engine.startWeakFiveChallenge(5, nullptr) == 5);
  assert(!engine.submitAnswer(false).correct);
  const uint16_t expected[] = {1, 2, 0, 3, 4, 4};
  for (uint16_t i = 0; i < 6; ++i) {
    const auto* item = engine.currentItem();
    assert(item && item->wordIdx == expected[i]);
    assert(item->isRequeue == (i == 2 || i == 5));
    // A retry hit must not count as independent, and a retry miss must not requeue.
    if (i == 4) assert(!engine.submitAnswer(true, true).correct);
    else if (i == 5) assert(!engine.submitAnswer(false).correct);
    else assert(engine.submitAnswer(true).correct);
  }
  assert(engine.expeditionFinished && engine.itemCount == 7);
  assert(engine.weakFive.total == 5 && engine.weakFive.independentHits == 3);
  assert(engine.summary.answered == 7 && engine.summary.correct == 4);
  assert(!engine.firstAnsweredToday(0) && engine.words[0].hist == 0x0E);

  assert(engine.startWeakFiveChallenge(2, nullptr) == 2);
  assert(!engine.submitAnswer(false).correct);
  assert(engine.currentItem()->wordIdx == 1);
  assert(engine.submitAnswer(true).correct);
  assert(engine.currentItem()->wordIdx == 0 && engine.currentItem()->isRequeue);
  assert(engine.submitAnswer(true).correct);
  assert(engine.weakFive.total == 2 && engine.weakFive.independentHits == 1);
  assert(engine.startDailyExpedition(2, nullptr) == 2);
  assert(engine.weakFive.total == 0 && engine.weakFive.independentHits == 0);
}

void testRecallAndSaveFlag() {
  static_assert(sizeof(RewardSaveV37) == 30 && offsetof(RewardSaveV37, flags) == 1);
  static_assert(wp_rewards::RECALL_MODE_ON == (1 << 4));
  RewardSaveV37 save{};
  assert(!(save.flags & wp_rewards::RECALL_MODE_ON));
  save.flags = wp_rewards::LIGHT_TOUCH_OFF | wp_rewards::RECALL_MODE_ON;
  assert(wp_rewards::validSave(save));
  assert(wp_rewards::rollDay(save, 2));
  uint8_t bytes[30]{};
  std::memcpy(bytes, &save, sizeof(bytes));
  assert(bytes[1] == 0x18);
  RewardSaveV37 restored{};
  std::memcpy(&restored, bytes, sizeof(bytes));
  assert(wp_rewards::validSave(restored));
  const bool enabled = restored.flags & wp_rewards::RECALL_MODE_ON;
  assert(RecallMode::shouldHide(enabled, false, 3, Q_EN_TO_CN));
  assert(RecallMode::shouldHide(enabled, false, 7, Q_CN_TO_EN));
  assert(!RecallMode::shouldHide(false, false, 7, Q_CN_TO_EN));
  assert(!RecallMode::shouldHide(enabled, true, 7, Q_EN_TO_CN));
  assert(!RecallMode::shouldHide(enabled, false, 2, Q_CN_TO_EN));
  assert(!RecallMode::shouldHide(enabled, false, 7, Q_FILL_BLANK));
}

void testWarmth() {
  WarmthDetector detector;
  assert(!detector.update(false, false, 30.0f, 0));
  assert(!detector.update(true, true, 30.0f, 1)); // No ambient baseline yet.
  assert(!detector.update(false, true, 20.0f, 2));
  assert(!detector.update(false, true, 23.2f, 3));
  assert(detector.baseline() > 20.09f && detector.baseline() < 20.11f);
  const float threshold = detector.baseline() + WarmthDetector::RiseC;
  assert(!detector.update(true, false, 35.0f, 4));
  assert(!detector.update(false, true, std::numeric_limits<float>::quiet_NaN(), 5));
  assert(!detector.update(true, true, threshold - 0.01f, 6));
  assert(detector.update(true, true, threshold, 7));
  assert(detector.warmedThisCover());
  assert(!detector.update(true, true, 25.0f, 15007)); // Only once per cover.
  assert(!detector.update(false, false, 25.0f, 15008));
  assert(detector.update(true, true, threshold, 15009));
  assert(!detector.update(false, false, 25.0f, 15010));
  assert(!detector.update(true, true, threshold, 30008));
  assert(detector.update(true, true, threshold, 30009));
  assert(detector.baseline() + WarmthDetector::RiseC == threshold);
}

void testDeskCards() {
  WordState words[] = {{1, 0, 0, 0}, {1, 2, 0, 0}, {1, 0, 0, 0}, {1, 4, 0, 0}};
  DeskScreensaver desk;
  desk.begin(words, 4, 10);
  assert(desk.index() == 1 && !desk.flipped());
  assert(!desk.tick(words, 4, 30009));
  assert(desk.tick(words, 4, 30010) && desk.index() == 3);
  desk.flip(30011);
  assert(desk.flipped() && !desk.tick(words, 4, 61000));
  desk.step(words, 4, false, 61001);
  assert(desk.index() == 1 && !desk.flipped());
  desk.step(words, 4, false, 61002);
  assert(desk.index() == 3);
  desk.step(words, 4, true, 61003);
  assert(desk.index() == 1);
  desk.flip(61004);
  desk.flip(61005);
  assert(!desk.flipped() && !desk.tick(words, 4, 91004));
  assert(desk.tick(words, 4, 91005) && desk.index() == 3);

  desk.begin(words, 1, 10);
  assert(desk.index() == 0 && !desk.tick(words, 1, 30010));
  desk.begin(words, 0, 10);
  assert(desk.index() == 0 && !desk.tick(words, 0, 30010));
  constexpr uint32_t nearWrap = UINT32_MAX - 10;
  desk.begin(words, 4, nearWrap);
  assert(desk.tick(words, 4, nearWrap + DeskScreensaver::RotateMs));
}

} // namespace

int main() {
  testWeakFiveRanking();
  testWeakFiveRetry();
  testRecallAndSaveFlag();
  testWarmth();
  testDeskCards();
}
