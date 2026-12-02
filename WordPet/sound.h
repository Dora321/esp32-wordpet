#pragma once
#include <Arduino.h>

constexpr int PIN_SPEAKER = 14;

struct ToneNote {
  uint16_t freq;
  uint16_t durMs;
};

class SoundEngine {
public:
  bool enabled = true;

  void begin() {
    ledcAttach(PIN_SPEAKER, 2000, 10);
    ledcWriteTone(PIN_SPEAKER, 0);
  }

  void play(const ToneNote* seq, int count) {
    if (!enabled || !seq || count <= 0) return;
    notes = seq;
    noteCount = count;
    noteIdx = 0;
    playing = true;
    startCurrent();
  }

  void update() {
    if (!playing) return;
    if (!enabled) { stop(); return; }
    if (millis() - noteStart >= notes[noteIdx].durMs) {
      noteIdx++;
      if (noteIdx >= noteCount) {
        stop();
      } else {
        startCurrent();
      }
    }
  }

  void stop() {
    playing = false;
    ledcWriteTone(PIN_SPEAKER, 0);
  }

  void playBoot()    { static const ToneNote s[] = {{523,70},{659,70},{784,70},{1047,140}}; play(s, 4); }
  void playMove()    { static const ToneNote s[] = {{880,32}}; play(s, 1); }
  void playSelect()  { static const ToneNote s[] = {{1047,35},{1319,45}}; play(s, 2); }
  void playBack()    { static const ToneNote s[] = {{659,35},{440,45}}; play(s, 2); }
  void playCorrect() { static const ToneNote s[] = {{587,55},{784,55},{1175,110}}; play(s, 3); }
  void playCombo()   { static const ToneNote s[] = {{659,50},{880,50},{1047,50},{1319,130}}; play(s, 4); }
  void playWrong()   { static const ToneNote s[] = {{280,100},{200,150}}; play(s, 2); }
  void playPurr()    { static const ToneNote s[] = {{330,45},{392,45},{330,45},{440,65}}; play(s, 4); }
  void playEat()     { static const ToneNote s[] = {{440,40},{554,40},{659,40},{880,80}}; play(s, 4); }
  void playLevelUp() { static const ToneNote s[] = {{523,70},{659,70},{784,70},{1047,80},{784,60},{1047,180}}; play(s, 6); }
  void playEvolve()  { static const ToneNote s[] = {{523,80},{659,80},{784,80},{988,80},{1047,100},{1319,100},{1568,260}}; play(s, 7); }

  void playComboStep(uint8_t combo, bool feverTriggered = false) {
    static constexpr uint16_t scale[] = {523, 587, 659, 784, 880, 1047, 1175, 1319, 1568, 1760};
    const uint8_t step = combo == 0 ? 0 : combo >= 10 ? 9 : combo - 1;
    const uint16_t root = scale[step];
    if (feverTriggered || (combo > 0 && combo % 5 == 0)) {
      dynBuf[0] = {root, 40};
      dynBuf[1] = {static_cast<uint16_t>(root * 5 / 4), 42};
      dynBuf[2] = {static_cast<uint16_t>(root * 3 / 2), 78};
      play(dynBuf, 3);
      return;
    }
    dynBuf[0] = {root, 36};
    dynBuf[1] = {static_cast<uint16_t>(2 * root), 48};
    play(dynBuf, 2);
  }

  void playFastCrit(bool keepAnswerSound = false) {
    static constexpr ToneNote flash[] = {{2093, 34}, {2637, 42}};
    if (!enabled) return;
    if (!keepAnswerSound || !playing || noteCount > 6) {
      play(flash, 2);
      return;
    }
    for (int i = noteCount - 1; i >= 0; --i) dynBuf[i + 2] = notes[i];
    dynBuf[0] = flash[0];
    dynBuf[1] = flash[1];
    play(dynBuf, noteCount + 2);
  }

  void playStamp(uint8_t grade) {
    static constexpr ToneNote b[] = {{392, 88}};
    static constexpr ToneNote a[] = {{523, 54}, {784, 100}};
    static constexpr ToneNote s[] = {{659, 48}, {1047, 56}, {1568, 135}};
    if (grade == 2) play(s, 3);
    else if (grade == 1) play(a, 2);
    else play(b, 1);
  }

  void playHighFive() { static constexpr ToneNote s[] = {{784, 38}, {1175, 52}, {1568, 110}}; play(s, 3); }

  void playComboBreak()    { static const ToneNote s[] = {{587,45},{440,55},{311,90}}; play(s, 3); }
  void playMonsterDefeat() { static const ToneNote s[] = {{659,50},{784,50},{1047,55},{1319,140}}; play(s, 4); }
  void playDontKnow()      { static const ToneNote s[] = {{494,45},{440,65}}; play(s, 2); }
  void playChest()         { static const ToneNote s[] = {{523,55},{659,55},{784,55},{1047,70},{1319,140}}; play(s, 5); }
  void playWobble()        { static const ToneNote s[] = {{220,34}}; play(s, 1); }

private:
  ToneNote dynBuf[8]{};
  const ToneNote* notes = nullptr;
  int noteCount = 0;
  int noteIdx = 0;
  uint32_t noteStart = 0;
  bool playing = false;

  void startCurrent() {
    noteStart = millis();
    uint16_t f = notes[noteIdx].freq;
    ledcWriteTone(PIN_SPEAKER, f);
  }
};
