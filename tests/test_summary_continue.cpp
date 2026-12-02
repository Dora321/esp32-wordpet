#include <cassert>
#include <cstring>

#include "rewards_v37.h"
#include "summary_flow.h"

namespace {

void assertLabel(const SummaryActionState& state, const char* expected, int expectedWidth) {
  char label[32];
  formatContinueLabel(state, label, sizeof(label));
  assert(std::strcmp(label, expected) == 0);

  // The display advances 6 pixels per ASCII character and 12 per Chinese glyph.
  int width = 0;
  for (const char* p = label; *p; ++p) {
    const auto byte = static_cast<unsigned char>(*p);
    if (byte < 0x80) width += 6;
    else if ((byte & 0xC0) != 0x80) width += 12;
  }
  assert(width == expectedWidth && width <= 84);
}

void testDailyActions() {
  SummaryActionState state;
  assert(state.continueKind() == CONT_NONE);
  assertLabel(state, "", 0);

  state.canReinforce = true;
  assert(state.continueKind() == CONT_DAILY_REINFORCE);
  assertLabel(state, "A巩固一轮", 54);

  state.remainingDaily = 5;
  assert(state.continueKind() == CONT_DAILY_REMAINING);
  assertLabel(state, "A继续(剩5)", 60);
  state.remainingDaily = 99;
  assert(state.continueKind() == CONT_DAILY_REMAINING);
  assertLabel(state, "A继续(剩99)", 66);
  state.remainingDaily = 120;
  assert(state.continueKind() == CONT_DAILY_REMAINING);
  assertLabel(state, "A继续远征", 54);
}

void testFreeActions() {
  SummaryActionState state;
  state.wasDaily = false;
  assert(state.continueKind() == CONT_NONE);
  state.canContinueFree = true;
  assert(state.continueKind() == CONT_FREE_ALL);
  assertLabel(state, "A再来一轮", 54);
  state.wrongOnly = true;
  assert(state.continueKind() == CONT_FREE_WRONG);
  assertLabel(state, "A再来一轮", 54);
  state.canContinueFree = false;
  assert(state.continueKind() == CONT_NONE);
  assertLabel(state, "", 0);
}

void testInputGuard() {
  const SummaryActionState state;
  assert(!state.inputReady(99, 100));
  assert(!state.inputReady(100, 100));
  assert(!state.inputReady(549, 100));
  assert(state.inputReady(550, 100));
  assert(!state.inputReady(449, 0));
  assert(state.inputReady(450, 0));

  constexpr uint32_t entered = UINT32_MAX - 199;
  assert(!state.inputReady(UINT32_MAX, entered));
  assert(!state.inputReady(0, entered));
  assert(!state.inputReady(249, entered));
  assert(state.inputReady(250, entered));
}

uint32_t zeroRng() { return 0; }

void testBoxContinuation(PostBoxContinue requested) {
  WordPetEngine engine;
  engine.reset(8);
  GrowthSaveV36 growth;
  RewardSaveV37 rewards;
  rewards.boxesPending = 2;
  uint8_t pending = requested;

  assert(takePostBoxContinue(pending, rewards.boxesPending) == POST_BOX_NONE);
  assert(pending == requested);
  assert(wp_rewards::openBox(rewards, engine, growth, zeroRng).kind != wp_rewards::BoxResult::NONE);
  assert(rewards.boxesPending == 1);
  assert(takePostBoxContinue(pending, rewards.boxesPending) == POST_BOX_NONE);
  assert(pending == requested);
  assert(wp_rewards::openBox(rewards, engine, growth, zeroRng).kind != wp_rewards::BoxResult::NONE);
  assert(rewards.boxesPending == 0);
  assert(takePostBoxContinue(pending, rewards.boxesPending) == requested);
  assert(takePostBoxContinue(pending, rewards.boxesPending) == POST_BOX_NONE);
  assert(rewards.boxesOpened == 2);
}

void testGiftAcrossRounds() {
  WordPetEngine engine;
  engine.reset(8);
  for (uint16_t i = 0; i < engine.vocabCount; ++i) {
    engine.words[i].box = 1;
    engine.words[i].dueDay = 2;
  }
  assert(engine.startDailyExpedition(engine.vocabCount, zeroRng) == 8);
  while (engine.currentItem()) engine.submitAnswer(true);
  assert(engine.expeditionFinished);
  uint16_t dailySummaryDay = engine.day.studyDay;
  RewardSaveV37 rewards;

  assert(engine.startDailyExpedition(engine.vocabCount, zeroRng) == 8);
  while (engine.currentItem()) engine.submitAnswer(true);
  assert(engine.expeditionFinished);
  assert(summaryGiftPending(dailySummaryDay, engine.day.studyDay));
  assert(!(rewards.dailyBits & wp_rewards::GIFT_CHECKED));

  assert(engine.startDailyExpedition(engine.vocabCount, zeroRng) == 8);
  engine.cancelExpedition();
  assert(!engine.expeditionFinished);
  assert(!summaryGiftPending(dailySummaryDay, engine.day.studyDay + 1));
  assert(summaryGiftPending(dailySummaryDay, engine.day.studyDay));
  assert(wp_rewards::checkGift(rewards, 0, 0) == wp_rewards::GIFT_FISH);
  dailySummaryDay = 0;
  assert(!summaryGiftPending(dailySummaryDay, engine.day.studyDay));
  assert(wp_rewards::checkGift(rewards, 0, 0) == wp_rewards::NO_GIFT);
}

} // namespace

int main() {
  testDailyActions();
  testFreeActions();
  testInputGuard();
  testBoxContinuation(POST_BOX_DAILY);
  testBoxContinuation(POST_BOX_FREE);
  testGiftAcrossRounds();
  std::puts("Summary continuation tests passed");
}
