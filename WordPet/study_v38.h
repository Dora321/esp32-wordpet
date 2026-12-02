#pragma once

#include <cstdint>

enum QuestionType : uint8_t { Q_EN_TO_CN = 0, Q_CN_TO_EN = 1, Q_FILL_BLANK = 2 };

struct WeakFiveTracker {
  static constexpr uint8_t Limit = 5;
  uint8_t total = 0;
  uint8_t independentHits = 0;

  void recordFirstAttempt(bool correct) {
    if (correct) ++independentHits;
  }

  static uint16_t retryPosition(uint16_t current, uint16_t end) {
    const uint16_t afterTwo = current + 3;
    return afterTwo < end ? afterTwo : end;
  }
};

struct RecallMode {
  static constexpr bool shouldHide(bool enabled, bool isNew, uint8_t box, QuestionType type) {
    return enabled && !isNew && box >= 3 && (type == Q_EN_TO_CN || type == Q_CN_TO_EN);
  }
};

class DeskScreensaver {
public:
  static constexpr uint32_t RotateMs = 30000;

  template<class Word>
  void begin(const Word* words, uint16_t count, uint32_t now) {
    index_ = 0;
    select(words, count, true, now, true);
  }

  template<class Word>
  void step(const Word* words, uint16_t count, bool forward, uint32_t now) {
    select(words, count, forward, now, false);
  }

  template<class Word>
  bool tick(const Word* words, uint16_t count, uint32_t now) {
    if (flipped_ || now - lastChange_ < RotateMs) return false;
    const uint16_t previous = index_;
    step(words, count, true, now);
    return previous != index_;
  }

  void flip(uint32_t now) {
    flipped_ = !flipped_;
    lastChange_ = now;
  }

  uint16_t index() const { return index_; }
  bool flipped() const { return flipped_; }

private:
  uint16_t index_ = 0;
  uint32_t lastChange_ = 0;
  bool flipped_ = false;

  template<class Word>
  void select(const Word* words, uint16_t count, bool forward, uint32_t now, bool includeCurrent) {
    flipped_ = false;
    lastChange_ = now;
    if (index_ >= count) index_ = 0;
    const uint16_t offset = includeCurrent ? 0 : 1;
    for (uint16_t n = 0; n < count; ++n) {
      const uint16_t candidate = (index_ + (forward ? n + offset : count - n - offset)) % count;
      if (words[candidate].box >= 1) {
        index_ = candidate;
        return;
      }
    }
    index_ = 0;
  }
};

class WarmthDetector {
public:
  static constexpr uint32_t CooldownMs = 15000;
  static constexpr float RiseC = 0.35f;

  bool update(bool covering, bool valid, float tempC, uint32_t now) {
    if (!covering) warmedThisCover_ = false;
    if (!valid || !(tempC >= -20.0f && tempC <= 80.0f)) return false;
    if (!covering) {
      baseTempC_ = hasBase_ ? baseTempC_ + (tempC - baseTempC_) / 32.0f : tempC;
      hasBase_ = true;
      return false;
    }
    if (!hasBase_ || warmedThisCover_ || tempC < baseTempC_ + RiseC ||
        (hasTriggered_ && now - lastTrigger_ < CooldownMs)) return false;
    lastTrigger_ = now;
    hasTriggered_ = warmedThisCover_ = true;
    return true;
  }

  bool warmedThisCover() const { return warmedThisCover_; }
  float baseline() const { return baseTempC_; }

private:
  float baseTempC_ = 0.0f;
  uint32_t lastTrigger_ = 0;
  bool hasBase_ = false, hasTriggered_ = false, warmedThisCover_ = false;
};
