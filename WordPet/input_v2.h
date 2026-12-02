#pragma once
#ifdef ARDUINO
#include <Arduino.h>
#else
#include <stdint.h>
#endif

enum InputV2Button : uint8_t {
  BTN_UP = 0, BTN_RIGHT, BTN_DOWN, BTN_LEFT, BTN_A, BTN_B, BTN_COUNT
};

class InputV2 {
public:
  uint32_t lastAnyInputMs = 0;

  void begin(uint32_t nowMs = millis()) {
    pressedLatch = 0;
    crossLatch = false;
    lockDuration = 0;
    waitAllReleased = false;
    pendingDir = submittedDir = -1;
    wobble = false;
    lastAnyInputMs = nowMs;
    for (uint8_t id = 0; id < BTN_COUNT; ++id) {
      pinMode(Pins[id], id == BTN_RIGHT || id == BTN_A ? INPUT : INPUT_PULLUP);
      buttons[id] = {};
      buttons[id].raw = digitalRead(Pins[id]) == LOW;
      buttons[id].rawChangedAt = nowMs;
    }
  }

  void update(uint32_t nowMs = millis()) {
    for (uint8_t id = 0; id < BTN_COUNT; ++id) {
      Button& b = buttons[id];
      bool raw = digitalRead(Pins[id]) == LOW;
      b.pressed = false;
      if (raw != b.raw) {
        b.raw = raw;
        b.rawChangedAt = nowMs;
      }
      if (b.down != b.raw && nowMs - b.rawChangedAt >= DebounceMs) {
        b.down = b.raw;
        b.pressed = b.down;
        if (b.pressed) {
          b.pressedAt = b.rawChangedAt + DebounceMs;
          pressedLatch |= 1u << id;
        }
        lastAnyInputMs = nowMs;
      }
      if (b.down) lastAnyInputMs = nowMs;
    }
    sampleCross(nowMs);
  }

  bool justPressed(uint8_t id) const {
    return id < BTN_COUNT && (pressedLatch & (1u << id));
  }

  bool hasLatchedInput() const { return pressedLatch || crossLatch; }
  void consumeFrame() {
    pressedLatch = 0;
    crossLatch = false;
  }

  bool isDown(uint8_t id) const {
    return id < BTN_COUNT && buttons[id].down;
  }

  uint32_t heldMs(uint8_t id, uint32_t nowMs) const {
    return isDown(id) ? nowMs - buttons[id].pressedAt : 0;
  }

  void lockCross(uint32_t nowMs, uint32_t durMs = 250) {
    lockStartedAt = nowMs;
    lockDuration = durMs;
    waitAllReleased = crossHeld();
    crossLatch = false;
    pendingDir = submittedDir = -1;
    wobble = false;
  }

  int8_t pollCrossSubmit(uint32_t nowMs, bool& outWobble) {
    finishCrossWindow(nowMs);
    outWobble = wobble;
    crossLatch = false;
    int8_t result = submittedDir;
    wobble = false;
    submittedDir = -1;
    return result;
  }

private:
  static constexpr uint8_t Pins[BTN_COUNT] = {2, 35, 13, 27, 34, 12};
  static constexpr uint32_t DebounceMs = 25;
  static constexpr uint32_t RockWindowMs = 40;

  struct Button {
    uint32_t rawChangedAt = 0, pressedAt = 0;
    bool raw = false, down = false, pressed = false;
  };

  Button buttons[BTN_COUNT]{};
  uint8_t pressedLatch = 0;
  uint32_t lockStartedAt = 0, lockDuration = 0, pendingSince = 0;
  int8_t pendingDir = -1, submittedDir = -1;
  bool waitAllReleased = false, wobble = false, crossLatch = false;

  bool crossHeld() const {
    for (uint8_t id = BTN_UP; id <= BTN_LEFT; ++id) {
      if (buttons[id].raw || buttons[id].down) return true;
    }
    return false;
  }

  void finishCrossWindow(uint32_t nowMs) {
    if (pendingDir >= 0 && nowMs - pendingSince >= RockWindowMs) {
      submittedDir = pendingDir;
      crossLatch = true;
      pendingDir = -1;
      waitAllReleased = true;
    }
  }

  void sampleCross(uint32_t nowMs) {
    if (nowMs - lockStartedAt < lockDuration) {
      waitAllReleased = crossHeld();
      return;
    }
    if (lockDuration) {
      // A raw press sampled during the lock can finish debouncing after it.
      for (uint8_t id = BTN_UP; id <= BTN_LEFT; ++id) {
        const Button& b = buttons[id];
        if (b.raw && b.rawChangedAt - lockStartedAt < lockDuration) {
          waitAllReleased = true;
        }
      }
      lockDuration = 0;
    }
    if (waitAllReleased) {
      waitAllReleased = crossHeld();
      return;
    }
    if (submittedDir >= 0 || wobble) return;

    if (pendingDir < 0) {
      // Several edges can settle on the same update. Open from the earliest.
      for (uint8_t id = BTN_UP; id <= BTN_LEFT; ++id) {
        const Button& b = buttons[id];
        if (b.pressed && (pendingDir < 0 || nowMs - b.pressedAt > nowMs - pendingSince)) {
          pendingDir = id;
          pendingSince = b.pressedAt;
        }
      }
    }
    if (pendingDir < 0) return;

    for (uint8_t id = BTN_UP; id <= BTN_LEFT; ++id) {
      const Button& b = buttons[id];
      if (id != pendingDir && b.pressed && b.pressedAt - pendingSince < RockWindowMs) {
        pendingDir = -1;
        waitAllReleased = true;
        wobble = crossLatch = true;
        return;
      }
    }
    finishCrossWindow(nowMs);
  }
};
