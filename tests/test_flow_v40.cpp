#include <cassert>
#include <cstdio>
#include <cstring>

#include "flow_v40.h"
#include "rewards_v37.h"

namespace {

void testFastCrit() {
  assert(!FlowCrit::isFastCrit(true, false, 1000));
  assert(!FlowCrit::isFastCrit(false, true, 1000));
  assert(FlowCrit::isFastCrit(false, false, 1599));
  assert(!FlowCrit::isFastCrit(false, false, 1600));
}

int displayWidth(const char* text) {
  int width = 0;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
    if (*p < 0x80) width += 6;
    else if ((*p & 0xC0) == 0xC0) width += 12;
  }
  return width;
}

void testCharms() {
  unsigned seen = 0;
  for (uint32_t seed = 0; seed < 512; ++seed) {
    RoundCharm choices[3], again[3];
    drawCharmChoices(seed, choices);
    drawCharmChoices(seed, again);
    assert(std::memcmp(choices, again, sizeof(choices)) == 0);
    unsigned drawn = 0;
    for (const auto charm : choices) {
      assert(charm >= CHARM_BOLT && charm <= CHARM_TRIAL);
      assert(!(drawn & (1u << charm)));
      drawn |= 1u << charm;
    }
    seen |= drawn;
  }
  assert(seen == 0x1E);
  for (uint8_t charm = CHARM_BOLT; charm <= CHARM_TRIAL; ++charm) {
    const auto& card = CHARM_TEXT[charm];
    for (const char* text : {card.name, card.description, card.detail}) {
      assert(displayWidth(text) > 0 && displayWidth(text) <= 48);
    }
  }
  RoundCharmState state;
  assert(!state.comboBonus(true, 1200));
  assert(!state.shieldMistake(false));
  state.charm = CHARM_BOLT;
  assert(state.comboBonus(true, 1999) == 1);
  assert(!state.comboBonus(true, 2000));
  assert(!state.comboBonus(false, 500));
  state.charm = CHARM_LUCKY;
  assert(!state.luckyReward(true, 7));
  assert(!state.luckyReward(false, 8));
  assert(state.luckyReward(true, 8));
  assert(!state.luckyReward(true, 9));
}

void testComboAndShields() {
  WordPetEngine engine;
  engine.reset(6);
  for (auto& word : engine.words) {
    word.box = 1;
    word.dueDay = engine.day.studyDay;
  }
  assert(engine.startDailyExpedition(6, []() -> uint32_t { return 0; }) == 6);
  RoundCharmState state;
  state.charm = CHARM_BOLT;
  for (uint8_t i = 1; i <= 3; ++i) {
    const auto out = engine.submitAnswer(true, engine.currentQuestionType(), false, false,
                                         state.comboBonus(true, 1000));
    assert(out.combo == i * 2);
    assert(out.feverTriggered == (i == 3));
    assert(engine.stat.bestCombo == out.combo);
  }

  state.charm = CHARM_STEADY;
  wp_rewards::RoundBuff snack{true, false};
  assert(!state.shieldMistake(true));
  for (uint8_t i = 0; i < 3; ++i) {
    const uint16_t index = engine.currentItem()->wordIdx;
    const bool shield = state.shieldMistake(false) || snack.shieldMistake(false);
    assert(shield == (i < 2));
    assert(snack.milk == (i == 0));
    const auto out = engine.submitAnswer(false, engine.currentQuestionType(), false, shield);
    assert(out.combo == (i < 2 ? 6 : 0));
    assert(engine.words[index].lapses == 1);
  }
  assert(engine.currentItem()->isRequeue && !engine.currentItem()->requeuedFromNew);

  engine.reset(1);
  assert(engine.startDailyExpedition(1, []() -> uint32_t { return 0; }) == 1);
  assert(engine.currentItem()->isNew);
  engine.submitAnswer(false);
  assert(engine.currentItem()->isRequeue && engine.currentItem()->requeuedFromNew);
}

void testGrades() {
  assert(computeGrade(0, 0, 0, 0, false) == GRADE_B);
  assert(computeGrade(10, 8, 3, 2000, true) == GRADE_B);
  assert(computeGrade(10, 9, 3, 2000, true) == GRADE_A);
  assert(computeGrade(4, 4, 4, 2000, true) == GRADE_A);
  assert(computeGrade(5, 5, 2, 3001, false) == GRADE_A);
  assert(computeGrade(5, 5, 0, 3000, false) == GRADE_S);
  assert(computeGrade(5, 5, 3, 5000, false) == GRADE_S);
  assert(computeGrade(5, 5, 0, 5000, true) == GRADE_S);
  assert(computeGrade(UINT16_MAX, UINT16_MAX - 1, 0, 5000, false) == GRADE_A);
}

void testNemesis() {
  const WordState words[] = {
    {0, 0, 31, 0}, {0, 2, 2, 0}, {0, 1, 4, 0}, {0, 2, 5, 0x0F},
    {0, 3, 5, 0xF1}, {0, 4, 5, 0x01},
  };
  assert(NemesisFinder::find(words, 0) == UINT16_MAX);
  assert(NemesisFinder::find(words, 2) == UINT16_MAX);
  assert(NemesisFinder::find(words, 3) == 2);
  assert(NemesisFinder::find(words, 4) == 3);
  assert(NemesisFinder::find(words, 6) == 4);
}

void testIslands() {
  const auto empty = IslandProgress::calculate(0, 0);
  assert(empty.islandNo == 1 && empty.totalIslands == 1);
  assert(empty.progressInIsland == 0 && empty.needForNext == 50);
  assert(std::strcmp(empty.name, "启程草地") == 0);
  const auto first = IslandProgress::calculate(49, 914);
  assert(first.islandNo == 1 && first.totalIslands == 19 && first.progressInIsland == 49 && first.needForNext == 1);
  const auto second = IslandProgress::calculate(50, 914);
  assert(second.islandNo == 2 && second.progressInIsland == 0 && second.needForNext == 50);
  assert(std::strcmp(second.name, "微风原野") == 0);
  const auto final = IslandProgress::calculate(914, 914);
  assert(final.islandNo == 19 && final.totalIslands == 19 && final.progressInIsland == 14);
  assert(IslandProgress::litCount(914) == 18 && final.needForNext == 36);
  assert(std::strcmp(final.name, "极光雪原") == 0);
  const auto complete = IslandProgress::calculate(100, 100);
  assert(complete.islandNo == 2 && complete.progressInIsland == 50 && complete.needForNext == 0);
}

void testFeverTiming() {
  assert(!FlowTiming::advanceAnswer(true, true, 159, true, true));
  assert(FlowTiming::advanceAnswer(true, true, 160, true, false));
  assert(FlowTiming::advanceAnswer(true, true, 160, false, true));
  assert(!FlowTiming::advanceAnswer(true, true, 339, false, false));
  assert(FlowTiming::advanceAnswer(true, true, 340, false, false));
  assert(!FlowTiming::advanceAnswer(true, false, 519, false, true));
  assert(FlowTiming::advanceAnswer(true, false, 520, false, false));
  assert(!FlowTiming::advanceAnswer(false, true, 340, false, true));
  assert(FlowTiming::advanceAnswer(false, true, 1250, false, false));
}

} // namespace

int main() {
  testFastCrit();
  testCharms();
  testComboAndShields();
  testGrades();
  testNemesis();
  testIslands();
  testFeverTiming();
  std::puts("PASS: WordPet v4.0 flow");
}
