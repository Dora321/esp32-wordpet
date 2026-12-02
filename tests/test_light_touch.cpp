#include <cassert>
#include <cstdio>
#include <initializer_list>

#include "light_touch.h"

namespace {

struct Samples {
  explicit Samples(bool calibrated = true) : calibrated(calibrated) {}

  LightTouchEvent read(int level, uint32_t now) {
    return detector.update(level, calibrated ? level : -1, now, ++sequence);
  }

  LightTouchDetector detector;
  uint32_t sequence = 0;
  bool calibrated;
};

void testPeekabooBoundaries() {
  Samples s;
  assert(s.read(220, 0) == LIGHT_TOUCH_NONE);
  assert(s.read(400, 100) == LIGHT_TOUCH_NONE); // Entry threshold is inclusive.
  assert(!s.detector.isCovering(219));
  assert(s.detector.isCovering(220));
  assert(s.read(321, 225) == LIGHT_TOUCH_NONE);
  assert(s.detector.isCovering(225)); // Hysteresis keeps the cover active.
  assert(s.read(320, 240) == LIGHT_TOUCH_PEEKABOO);
  assert(!s.detector.isCovering(240));

  for (const uint32_t held : {119u, 120u, 900u, 901u}) {
    s.detector.reset();
    assert(s.read(220, 0) == LIGHT_TOUCH_NONE);
    assert(s.read(420, 100) == LIGHT_TOUCH_NONE);
    assert(s.read(220, 100 + held) ==
           (held >= 120 && held <= 900 ? LIGHT_TOUCH_PEEKABOO : LIGHT_TOUCH_NONE));
  }
}

void testRubWindow() {
  for (const uint32_t gap : {1800u, 1801u}) {
    Samples s;
    assert(s.read(100, 0) == LIGHT_TOUCH_NONE);
    assert(s.read(450, 100) == LIGHT_TOUCH_NONE);
    assert(s.read(100, 250) == LIGHT_TOUCH_PEEKABOO);
    assert(s.read(450, 250 + gap - 150) == LIGHT_TOUCH_NONE);
    assert(s.read(100, 250 + gap) == (gap == 1800 ? LIGHT_TOUCH_RUB : LIGHT_TOUCH_PEEKABOO));
    if (gap == 1800) {
      assert(s.read(450, 2100) == LIGHT_TOUCH_NONE);
      assert(s.read(100, 2250) == LIGHT_TOUCH_PEEKABOO);
    }
  }
}

void testLongCoverAndReanchor() {
  for (const bool calibrated : {true, false}) {
    Samples s(calibrated);
    const int ambient = calibrated ? 100 : 2000;
    const int dark = calibrated ? 700 : 1000;
    const int darker = calibrated ? 950 : 650;
    assert(s.read(ambient, 0) == LIGHT_TOUCH_NONE);
    assert(s.read(dark, 50) == LIGHT_TOUCH_NONE);
    for (uint32_t now = 100; now < 1650; now += 50) {
      assert(s.read(dark, now) == LIGHT_TOUCH_NONE);
    }
    assert(s.read(dark, 1650) == LIGHT_TOUCH_TUCK_IN);
    for (uint32_t now = 1700; now < 10000; now += 50) {
      assert(s.read(dark, now) == LIGHT_TOUCH_NONE);
      assert(s.detector.isCovering(now) == (now < 5050));
    }
    assert(s.read(darker, 10000) == LIGHT_TOUCH_NONE);
    for (uint32_t now = 10050; now < 10200; now += 50) {
      assert(s.read(darker, now) == LIGHT_TOUCH_NONE);
    }
    assert(s.read(dark, 10200) == LIGHT_TOUCH_PEEKABOO); // The new baseline supports new gestures.
  }
}

void testDuplicateSamplesAndReset() {
  Samples s;
  assert(s.read(100, 0) == LIGHT_TOUCH_NONE);
  assert(s.detector.update(900, 900, 50, s.sequence) == LIGHT_TOUCH_NONE);
  assert(!s.detector.isCovering(250));
  assert(s.read(900, 300) == LIGHT_TOUCH_NONE);
  assert(s.detector.update(900, 900, 1900, s.sequence) == LIGHT_TOUCH_NONE);
  assert(s.read(900, 1901) == LIGHT_TOUCH_TUCK_IN);
  assert(s.detector.isCovering(1901));
  s.detector.reset();
  assert(!s.detector.isCovering(1902));
  assert(s.read(900, 1950) == LIGHT_TOUCH_NONE);
  assert(s.read(100, 2100) == LIGHT_TOUCH_NONE); // Releasing after a screen change is silent.

  s.detector.reset();
  assert(s.read(100, 0) == LIGHT_TOUCH_NONE);
  assert(s.read(900, 50) == LIGHT_TOUCH_NONE);
  assert(s.read(100, 200) == LIGHT_TOUCH_PEEKABOO);
  s.detector.reset();
  assert(s.read(100, 250) == LIGHT_TOUCH_NONE);
  assert(s.read(900, 300) == LIGHT_TOUCH_NONE);
  assert(s.read(100, 450) == LIGHT_TOUCH_PEEKABOO);
}

void testDriftAndRawPolarity() {
  for (const int covered : {1500, 2500}) {
    Samples s(false);
    assert(s.read(2000, 0) == LIGHT_TOUCH_NONE);
    assert(s.read(covered, 50) == LIGHT_TOUCH_NONE);
    assert(s.detector.isCovering(170));
    assert(s.read(2000, 200) == LIGHT_TOUCH_PEEKABOO);
  }

  Samples darkRoom(false);
  for (uint32_t now = 0; now <= 6000; now += 50) {
    assert(darkRoom.read(30 + (now / 50 % 2 ? 25 : 0), now) == LIGHT_TOUCH_NONE);
    assert(!darkRoom.detector.isCovering(now));
  }

  Samples drift;
  assert(drift.read(100, 0) == LIGHT_TOUCH_NONE);
  for (int i = 1; i <= 200; ++i) {
    assert(drift.read(100 + i * 2, i * 50) == LIGHT_TOUCH_NONE);
    assert(!drift.detector.isCovering(i * 50));
  }
  assert(drift.read(750, 10050) == LIGHT_TOUCH_NONE);
  assert(drift.read(500, 10200) == LIGHT_TOUCH_PEEKABOO);
}

void testNightDebounce() {
  LightNightDebounce night;
  night.observe(749, 0);
  assert(!night.nightMode(false, false, 6000));
  night.observe(750, 6000);
  assert(!night.nightMode(false, false, 10999));
  assert(!night.nightMode(false, true, 11000));
  assert(night.nightMode(false, false, 11000));
  night.observe(551, 11000);
  assert(night.nightMode(true, false, 13000));
  night.observe(550, 13000);
  assert(night.nightMode(true, false, 14499));
  night.observe(551, 14499); // A gap cancels the bright streak.
  night.observe(550, 14500);
  assert(night.nightMode(true, false, 15999));
  assert(!night.nightMode(true, false, 16000));
  night.reset();
  assert(!night.nightMode(false, false, 20000));

  Samples s;
  assert(s.read(200, 0) == LIGHT_TOUCH_NONE);
  night.observe(200, 0);
  for (uint32_t now = 50; now <= 6000; now += 50) {
    const int level = now < 4950 ? 900 : 200;
    s.read(level, now);
    night.observe(level, now);
    assert(!night.nightMode(false, s.detector.isCovering(now), now));
  }
}

void testMillisAndSequenceWrap() {
  LightTouchDetector detector;
  assert(detector.update(0, 100, UINT32_MAX - 200, UINT32_MAX - 1) == LIGHT_TOUCH_NONE);
  assert(detector.update(0, 800, UINT32_MAX - 100, UINT32_MAX) == LIGHT_TOUCH_NONE);
  assert(detector.isCovering(20));
  assert(detector.update(0, 100, 50, 0) == LIGHT_TOUCH_PEEKABOO);

  LightNightDebounce night;
  night.observe(800, UINT32_MAX - 4000);
  assert(!night.nightMode(false, false, 998));
  assert(night.nightMode(false, false, 999));
}

} // namespace

int main() {
  testPeekabooBoundaries();
  testRubWindow();
  testLongCoverAndReanchor();
  testDuplicateSamplesAndReset();
  testDriftAndRawPolarity();
  testNightDebounce();
  testMillisAndSequenceWrap();
  std::puts("PASS: light touch gestures, drift, sample sequencing, and night debounce");
}
