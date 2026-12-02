#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

enum SummaryContinueKind : uint8_t {
  CONT_NONE = 0,
  CONT_DAILY_REMAINING,
  CONT_DAILY_REINFORCE,
  CONT_FREE_ALL,
  CONT_FREE_WRONG
};

struct SummaryActionState {
  bool wasDaily = true;
  bool wrongOnly = false;
  uint16_t remainingDaily = 0;
  bool canReinforce = false;
  bool canContinueFree = false;

  SummaryContinueKind continueKind() const {
    if (wasDaily) {
      if (remainingDaily > 0) return CONT_DAILY_REMAINING;
      return canReinforce ? CONT_DAILY_REINFORCE : CONT_NONE;
    }
    if (!canContinueFree) return CONT_NONE;
    return wrongOnly ? CONT_FREE_WRONG : CONT_FREE_ALL;
  }

  bool inputReady(uint32_t nowMs, uint32_t enteredAtMs) const {
    return static_cast<int32_t>(nowMs - enteredAtMs) >= 450;
  }
};

inline bool summaryConsumesSnackBuff(SummaryContinueKind kind) {
  return kind == CONT_DAILY_REMAINING;
}

inline void formatContinueLabel(const SummaryActionState& state, char* out, size_t cap) {
  if (!cap) return;
  const char* label = "";
  switch (state.continueKind()) {
    case CONT_DAILY_REMAINING:
      if (state.remainingDaily <= 99) {
        std::snprintf(out, cap, "A继续(剩%u)", static_cast<unsigned>(state.remainingDaily));
        return;
      }
      label = "A继续远征";
      break;
    case CONT_DAILY_REINFORCE: label = "A巩固一轮"; break;
    case CONT_FREE_ALL:
    case CONT_FREE_WRONG: label = "A再来一轮"; break;
    case CONT_NONE: break;
  }
  std::snprintf(out, cap, "%s", label);
}

enum PostBoxContinue : uint8_t {
  POST_BOX_NONE = 0,
  POST_BOX_DAILY,
  POST_BOX_FREE
};

inline uint8_t takePostBoxContinue(uint8_t& pending, uint8_t boxesPending) {
  if (boxesPending) return POST_BOX_NONE;
  const uint8_t next = pending;
  pending = POST_BOX_NONE;
  return next;
}

inline bool summaryGiftPending(uint16_t completedDay, uint16_t studyDay) {
  return completedDay != 0 && completedDay == studyDay;
}
