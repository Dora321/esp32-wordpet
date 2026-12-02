#pragma once

#include <cstdint>

namespace wp_duel {
inline constexpr uint8_t ROUND_COUNT = 5;
inline constexpr uint16_t NO_SCORE = UINT16_MAX;
inline constexpr uint32_t ANSWER_MS = 8000;
inline constexpr uint32_t TIMEOUT_MS = 8000;

inline bool peerTimedOut(uint32_t now, uint32_t lastPeerMs) {
  // The Wi-Fi callback may run after the application sampled its frame time.
  return static_cast<int32_t>(now - lastPeerMs) > static_cast<int32_t>(TIMEOUT_MS);
}

enum RoundStatus : uint8_t { WAITING, CONFIRMED, INTERRUPTED };

struct RoundScore {
  uint16_t localAnswer = NO_SCORE;
  uint16_t peerAnswer = NO_SCORE;
  bool localSent = false;
  bool peerReceived = false;
  bool localAcked = false;
  uint8_t retries = 0;
  uint32_t lastSentMs = 0;

  void send(uint16_t answer, uint32_t now) {
    localAnswer = answer;
    localSent = true;
    lastSentMs = now;
  }

  bool retryDue(uint32_t now) {
    if (!localSent || localAcked || retries >= 3 || now - lastSentMs < 250) return false;
    ++retries;
    lastSentMs = now;
    return true;
  }

  bool receive(uint16_t answer) {
    if (answer != NO_SCORE && answer >= ANSWER_MS) return false;
    if (peerReceived) return peerAnswer == answer;
    peerAnswer = answer;
    peerReceived = true;
    return true;
  }

  void acknowledge(uint16_t answer) {
    if (localSent && localAnswer == answer) localAcked = true;
  }

  RoundStatus status(uint32_t now, uint32_t lastPeerMs, uint32_t roundElapsed) const {
    if (peerTimedOut(now, lastPeerMs)) return INTERRUPTED;
    if (peerReceived && localAcked) return CONFIRMED;
    return roundElapsed > ANSWER_MS + TIMEOUT_MS ? INTERRUPTED : WAITING;
  }
};
}  // namespace wp_duel
