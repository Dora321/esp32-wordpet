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
    if (!enabled) return;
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
  void playMove()    { static const ToneNote s[] = {{880,22}}; play(s, 1); }
  void playSelect()  { static const ToneNote s[] = {{1047,35},{1319,45}}; play(s, 2); }
  void playBack()    { static const ToneNote s[] = {{659,35},{440,45}}; play(s, 2); }
  void playCorrect() { static const ToneNote s[] = {{587,55},{784,55},{1175,110}}; play(s, 3); }
  void playCombo()   { static const ToneNote s[] = {{659,50},{880,50},{1047,50},{1319,130}}; play(s, 4); }
  void playWrong()   { static const ToneNote s[] = {{280,100},{200,150}}; play(s, 2); }
  void playPurr()    { static const ToneNote s[] = {{330,45},{392,45},{330,45},{440,65}}; play(s, 4); }
  void playEat()     { static const ToneNote s[] = {{440,40},{554,40},{659,40},{880,80}}; play(s, 4); }
  void playLevelUp() { static const ToneNote s[] = {{523,70},{659,70},{784,70},{1047,80},{784,60},{1047,180}}; play(s, 6); }
  void playEvolve()  { static const ToneNote s[] = {{523,80},{659,80},{784,80},{988,80},{1047,100},{1319,100},{1568,260}}; play(s, 7); }

private:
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
