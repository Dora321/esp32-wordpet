#pragma once

#include <stdint.h>

enum LightTouchEvent : uint8_t {
  LIGHT_TOUCH_NONE,
  LIGHT_TOUCH_PEEKABOO,
  LIGHT_TOUCH_RUB,
  LIGHT_TOUCH_TUCK_IN
};

class LightTouchDetector {
 public:
  LightTouchEvent update(int adc, int calibratedDarkness, uint32_t nowMs, uint32_t sampleSeq) {
    if (hasSample && sampleSeq == lastSampleSeq) return LIGHT_TOUCH_NONE;
    lastSampleSeq = sampleSeq;
    const bool calibrated = calibratedDarkness >= 0;
    const int sample = calibrated ? calibratedDarkness : adc;
    if (!hasSample || calibrated != wasCalibrated) {
      hasSample = true;
      wasCalibrated = calibrated;
      ambientQ4 = sample * 16;
      state = IDLE;
      peekPending = false;
      return LIGHT_TOUCH_NONE;
    }

    const int ambient = (ambientQ4 + 8) / 16;
    int delta = sample - ambient;
    if (!calibrated && delta < 0) delta = -delta;
    const int proportional = ambient * 22 / 100;
    const int enter = calibrated ? 180 : (proportional > 240 ? proportional : 240);
    const int exit = calibrated ? 100 : enter * 60 / 100;

    if (state == REANCHORING) {
      followAmbient(sample);
      if (delta <= exit) state = IDLE;
      return LIGHT_TOUCH_NONE;
    }
    if (state == IDLE) {
      if (delta >= enter) {
        state = COVERED;
        coveredSince = nowMs;
        tucked = false;
      } else {
        followAmbient(sample);
      }
      return LIGHT_TOUCH_NONE;
    }

    const uint32_t held = nowMs - coveredSince;
    if (delta <= exit) {
      state = IDLE;
      followAmbient(sample);
      if (held < MIN_COVER_MS) return LIGHT_TOUCH_NONE;
      if (held > 900) {
        peekPending = false;
        return LIGHT_TOUCH_NONE;
      }
      if (peekPending && nowMs - lastPeekMs <= 1800) {
        peekPending = false;
        return LIGHT_TOUCH_RUB;
      }
      peekPending = true;
      lastPeekMs = nowMs;
      return LIGHT_TOUCH_PEEKABOO;
    }

    if (held >= MAX_COVER_MS) {
      state = REANCHORING;
      peekPending = false;
      followAmbient(sample);
    } else if (!tucked && held >= 1600) {
      tucked = true;
      peekPending = false;
      return LIGHT_TOUCH_TUCK_IN;
    }
    return LIGHT_TOUCH_NONE;
  }

  bool isCovering(uint32_t nowMs) const {
    const uint32_t held = nowMs - coveredSince;
    return state == COVERED && held >= MIN_COVER_MS && held < MAX_COVER_MS;
  }

  void reset() { *this = LightTouchDetector{}; }

 private:
  static constexpr uint32_t MIN_COVER_MS = 120, MAX_COVER_MS = 5000;
  enum State : uint8_t { IDLE, COVERED, REANCHORING };

  void followAmbient(int sample) {
    // Keep fractional precision so the EMA still follows small, gradual changes.
    ambientQ4 = (ambientQ4 * 15 + sample * 16 + 8) / 16;
  }

  int ambientQ4 = 0;
  uint32_t lastSampleSeq = 0, coveredSince = 0, lastPeekMs = 0;
  State state = IDLE;
  bool hasSample = false, wasCalibrated = false, tucked = false, peekPending = false;
};

class LightNightDebounce {
 public:
  void observe(int darkness, uint32_t nowMs) {
    const Band next = darkness < 0 ? UNCALIBRATED
                    : darkness >= 750 ? DARK
                    : darkness <= 550 ? BRIGHT : BETWEEN;
    if (next != band) {
      band = next;
      since = nowMs;
    }
  }

  bool nightMode(bool wasNight, bool covering, uint32_t nowMs) const {
    if (band == UNCALIBRATED) return false;
    if (wasNight) return band != BRIGHT || nowMs - since < 1500;
    return band == DARK && !covering && nowMs - since >= 5000;
  }

  void reset() { *this = LightNightDebounce{}; }

 private:
  enum Band : uint8_t { UNCALIBRATED, BRIGHT, BETWEEN, DARK };
  Band band = UNCALIBRATED;
  uint32_t since = 0;
};
