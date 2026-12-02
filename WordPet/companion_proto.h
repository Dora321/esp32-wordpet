#pragma once

#ifdef ARDUINO
#include <Arduino.h>
#include <LittleFS.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "storage_v2.h"

struct CompanionPackSlot {
  char name[25];
  uint16_t wordCount;
  uint8_t stars;
};

struct CompanionSnapshot {
  uint16_t studyDay, totalDays, fish, lv, vocabCount, dueCount, overdueCount, monstersTamed;
  uint32_t answered, correct, lastSyncEpoch, deviceEpoch;
  int16_t tzMin;
  uint8_t stage, branch, hunger, mood, activePack, packMask, decoOwned, decoEquipped, bossWins;
  uint8_t newPerDay;
  uint16_t packSlotMask, firstRoundSeen;
  CompanionPackSlot slots[TOTAL_PACK_SLOTS];
  uint16_t boxCounts[8];
  char packName[25];
  float tempC;
  int lightAdc;
};

struct CompanionProfile {
  uint32_t gp, plaqueLevel;
  uint16_t companionDays, perfectStreak, bestPerfectStreak, fishVault, starBits, accOwned;
  uint16_t treasureOwned, badgeBits, boxesOpened;
  uint8_t shields, fishToday, eggProgress, accEquip[2], skinOwned, skinEquipped;
  uint8_t shards, dust, boxesPending, questBits;
  bool lightTouchOn, recallOn, tempValid;
  int16_t tempC10;
};

struct WeakWordItem {
  char en[20];
  char cnShort[24];
  uint8_t box;
  uint8_t lapses;
};

struct CompanionLogItem {
  uint16_t studyDay;
  uint32_t epoch;
  uint8_t answered, correct, newLearned, promoted;
};

struct CompanionHooks {
  void* userCtx = nullptr;
  void (*getSnapshot)(void* ctx, CompanionSnapshot& out) = nullptr;
  uint8_t (*getWeakWords)(void* ctx, WeakWordItem* out, uint8_t maxItems) = nullptr;
  uint16_t (*getDayLogs)(void* ctx, CompanionLogItem* out, uint16_t maxItems) = nullptr;
  void (*onSyncTime)(void* ctx, uint32_t epoch, int16_t tzMin) = nullptr;
  bool (*onSelectPack)(void* ctx, uint8_t packId) = nullptr;
  bool (*onPackReady)(void* ctx, uint8_t packId, const char* path) = nullptr;
  bool (*onDeletePack)(void* ctx, uint8_t packId) = nullptr;
  void (*streamCsv)(void* ctx, Print& out, bool includeIpa) = nullptr;
  size_t (*exportBackup)(void* ctx, uint8_t* out, size_t capacity) = nullptr;
  bool (*restoreBackup)(void* ctx, const uint8_t* data, size_t size) = nullptr;
  bool (*getProfile)(void* ctx, CompanionProfile& out) = nullptr;
};

namespace wp_companion_detail {

inline int hexDigit(char ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  return -1;
}

inline bool decimalDigit(char ch) { return ch >= '0' && ch <= '9'; }

struct Value {
  const char* data = nullptr;
  size_t size = 0;
  bool quoted = false;

  // All command keys and string fields are ASCII. Decode escaped ASCII on demand.
  bool nextChar(size_t& i, char& ch) const {
    if (i == size) return false;
    ch = data[i++];
    if (!quoted || ch != '\\') return true;
    if (i == size) return false;
    ch = data[i++];
    switch (ch) {
      case '"': case '\\': case '/': return true;
      case 'b': ch = '\b'; return true;
      case 'f': ch = '\f'; return true;
      case 'n': ch = '\n'; return true;
      case 'r': ch = '\r'; return true;
      case 't': ch = '\t'; return true;
      case 'u': {
        if (size - i < 4) return false;
        unsigned code = 0;
        for (unsigned digit = 0; digit < 4; ++digit) {
          const int value = hexDigit(data[i++]);
          if (value < 0) return false;
          code = (code << 4) | value;
        }
        if (code > 0x7F) return false;
        ch = static_cast<char>(code);
        return true;
      }
      default: return false;
    }
  }

  bool matches(const char* expected) const {
    size_t i = 0;
    char ch;
    while (*expected) {
      if (!nextChar(i, ch) || ch != *expected++) return false;
    }
    return i == size;
  }
};

class CommandFields {
public:
  enum Key { CMD, EPOCH, TZ_MIN, PACK_ID, SIZE, CRC32, SEQ, B64, CRC, KEY_COUNT };

  const Value& operator[](Key key) const { return values_[key]; }

  bool parse(const char* json, size_t length) {
    const char* pos = json;
    const char* end = json + length;
    skipSpace(pos, end);
    if (!take(pos, end, '{')) return false;
    skipSpace(pos, end);
    if (!take(pos, end, '}')) {
      do {
        Value key, value;
        skipSpace(pos, end);
        if (!parseString(pos, end, key)) return false;
        skipSpace(pos, end);
        if (!take(pos, end, ':')) return false;
        skipSpace(pos, end);
        if (!parseValue(pos, end, value)) return false;
        for (unsigned i = 0; i < KEY_COUNT; ++i) {
          if (!key.matches(names_[i])) continue;
          if (values_[i].data) return false;
          values_[i] = value;
          break;
        }
        skipSpace(pos, end);
      } while (take(pos, end, ','));
      if (!take(pos, end, '}')) return false;
    }
    skipSpace(pos, end);
    return pos == end;
  }

private:
  static constexpr const char* names_[KEY_COUNT] = {
      "cmd", "epoch", "tzMin", "packId", "size", "crc32", "seq", "b64", "crc"};
  Value values_[KEY_COUNT]{};

  static void skipSpace(const char*& pos, const char* end) {
    while (pos != end && (*pos == ' ' || *pos == '\t' || *pos == '\r' || *pos == '\n')) ++pos;
  }

  static bool take(const char*& pos, const char* end, char ch) {
    if (pos == end || *pos != ch) return false;
    ++pos;
    return true;
  }

  static bool parseString(const char*& pos, const char* end, Value& out) {
    if (!take(pos, end, '"')) return false;
    const char* start = pos;
    while (pos != end) {
      const char ch = *pos++;
      if (ch == '"') {
        out = {start, static_cast<size_t>(pos - start - 1), true};
        return true;
      }
      if (static_cast<unsigned char>(ch) < 0x20) return false;
      if (ch != '\\') continue;
      if (pos == end || !*pos) return false;
      const char escaped = *pos++;
      if (escaped == 'u') {
        for (unsigned i = 0; i < 4; ++i) {
          if (pos == end || hexDigit(*pos++) < 0) return false;
        }
      } else if (!std::strchr("\"\\/bfnrt", escaped)) {
        return false;
      }
    }
    return false;
  }

  static bool parseValue(const char*& pos, const char* end, Value& out) {
    if (pos == end) return false;
    if (*pos == '"') return parseString(pos, end, out);
    const char* start = pos;
    take(pos, end, '-');
    if (!take(pos, end, '0')) {
      if (pos == end || !decimalDigit(*pos)) return false;
      do { ++pos; } while (pos != end && decimalDigit(*pos));
    }
    out = {start, static_cast<size_t>(pos - start), false};
    return true;
  }
};

inline bool readUnsigned(const Value& value, uint32_t& out, bool allowHex = false) {
  char digits[12];
  size_t count = 0;
  for (size_t i = 0; i < value.size;) {
    if (count == sizeof(digits) || !value.nextChar(i, digits[count])) return false;
    ++count;
  }
  unsigned base = 10;
  size_t first = 0;
  if (allowHex && value.quoted) {
    if (count >= 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) {
      base = 16;
      first = 2;
    } else {
      for (size_t i = 0; i < count; ++i) {
        if (hexDigit(digits[i]) >= 10) base = 16;
      }
    }
  }
  if (first == count) return false;
  uint32_t number = 0;
  for (size_t i = first; i < count; ++i) {
    const int digit = hexDigit(digits[i]);
    if (digit < 0 || static_cast<unsigned>(digit) >= base ||
        number > (UINT32_MAX - digit) / base) return false;
    number = number * base + digit;
  }
  out = number;
  return true;
}

inline bool readTimezone(Value value, int16_t& out) {
  size_t i = 0;
  char first;
  if (!value.nextChar(i, first)) return false;
  const bool negative = first == '-';
  if (negative) {
    value.data += i;
    value.size -= i;
  }
  uint32_t magnitude;
  if (!readUnsigned(value, magnitude) || magnitude > (negative ? 32768u : 32767u)) return false;
  const int32_t minutes = static_cast<int32_t>(magnitude);
  out = static_cast<int16_t>(negative ? -minutes : minutes);
  return true;
}

static constexpr size_t CHUNK_BYTES = 192;

inline int base64Digit(char ch) {
  if (ch >= 'A' && ch <= 'Z') return ch - 'A';
  if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
  if (ch >= '0' && ch <= '9') return ch - '0' + 52;
  if (ch == '+') return 62;
  if (ch == '/') return 63;
  return -1;
}

inline bool decodeBase64(const Value& b64, uint8_t (&out)[CHUNK_BYTES], size_t& size) {
  size = 0;
  if (!b64.quoted || !b64.size) return false;
  for (size_t i = 0; i < b64.size;) {
    char group[4];
    for (char& ch : group) {
      if (!b64.nextChar(i, ch)) return false;
    }
    const int a = base64Digit(group[0]);
    const int b = base64Digit(group[1]);
    const int c = base64Digit(group[2]);
    const int d = base64Digit(group[3]);
    if (a < 0 || b < 0 || size == CHUNK_BYTES) return false;
    out[size++] = static_cast<uint8_t>((a << 2) | (b >> 4));
    if (c < 0) return group[2] == '=' && group[3] == '=' && !(b & 15) && i == b64.size;
    out[size++] = static_cast<uint8_t>((b << 4) | (c >> 2));
    if (d < 0) return group[3] == '=' && !(c & 3) && i == b64.size;
    out[size++] = static_cast<uint8_t>((c << 6) | d);
  }
  return true;
}

inline uint32_t updateCrc(uint32_t crc, const uint8_t* data, size_t size) {
  while (size--) {
    crc ^= *data++;
    for (unsigned bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0);
    }
  }
  return crc;
}

inline void writeString(Print& out, const char* value, size_t capacity) {
  out.write('"');
  for (size_t i = 0; i < capacity && value[i]; ++i) {
    const auto ch = static_cast<uint8_t>(value[i]);
    if (ch == '"' || ch == '\\') out.write('\\');
    if (ch < 0x20) {
      char escaped[7];
      std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(ch));
      out.print(escaped);
    } else {
      out.write(ch);
    }
  }
  out.write('"');
}

}  // namespace wp_companion_detail

class CompanionProto {
public:
  static constexpr size_t LINE_BYTES = 512;

  CompanionProto() = default;
  explicit CompanionProto(const CompanionHooks& hooks) : hooks_(hooks) {}
  CompanionProto(const CompanionProto&) = delete;
  CompanionProto& operator=(const CompanionProto&) = delete;

  void begin(const CompanionHooks& hooks) { setHooks(hooks); }
  void setHooks(const CompanionHooks& hooks) { hooks_ = hooks; }

  void handleCommandJson(const char* json, Print& out) {
    const size_t length = json ? strnlen(json, LINE_BYTES) : 0;
    handleCommandJson(json, length, out);
  }

  void handleCommandJson(const char* json, size_t length, Print& out) {
    handle(json, length, out, false);
  }

  static bool isCsvCommand(const char* json, size_t length) {
    Fields fields;
    return parseFields(json, length, fields) && isCsv(fields[Fields::CMD]);
  }

  void writeCsv(Print& out, bool includeIpa = false) {
    if (hooks_.streamCsv) {
      hooks_.streamCsv(hooks_.userCtx, out, includeIpa);
    } else {
      out.print("en,pos,cnShort,box,lapses,dueDay\n");
    }
  }

  void writeProfileJson(Print& out) {
    CompanionProfile p{};
    if (!hooks_.getProfile) return error(out, "unsupported");
    if (!hooks_.getProfile(hooks_.userCtx, p)) return error(out, "profile");
    out.print("{\"ok\":true,\"profile\":{");
    numberField(out, "\"gp\":", p.gp);
    numberField(out, ",\"companionDays\":", p.companionDays);
    numberField(out, ",\"perfectStreak\":", p.perfectStreak);
    numberField(out, ",\"bestPerfectStreak\":", p.bestPerfectStreak);
    numberField(out, ",\"shields\":", p.shields);
    numberField(out, ",\"fishToday\":", p.fishToday);
    numberField(out, ",\"fishVault\":", p.fishVault);
    numberField(out, ",\"plaqueLevel\":", p.plaqueLevel);
    numberField(out, ",\"eggProgress\":", p.eggProgress);
    numberField(out, ",\"starBits\":", p.starBits);
    numberField(out, ",\"accOwned\":", p.accOwned);
    numberField(out, ",\"accEquip\":[", p.accEquip[0]);
    numberField(out, ",", p.accEquip[1]);
    out.write(']');
    numberField(out, ",\"skinOwned\":", p.skinOwned);
    numberField(out, ",\"skinEquipped\":", p.skinEquipped);
    numberField(out, ",\"treasureOwned\":", p.treasureOwned);
    numberField(out, ",\"badgeBits\":", p.badgeBits);
    numberField(out, ",\"shards\":", p.shards);
    numberField(out, ",\"dust\":", p.dust);
    numberField(out, ",\"boxesPending\":", p.boxesPending);
    numberField(out, ",\"boxesOpened\":", p.boxesOpened);
    numberField(out, ",\"questBits\":", p.questBits);
    out.print(p.lightTouchOn ? ",\"lightTouchOn\":true" : ",\"lightTouchOn\":false");
    out.print(p.recallOn ? ",\"recallOn\":true" : ",\"recallOn\":false");
    out.print(p.tempValid ? ",\"tempValid\":true" : ",\"tempValid\":false");
    numberField(out, ",\"tempC10\":", p.tempC10);
    out.print("}}\n");
  }

  bool writeBackupRaw(Print& out) {
    if (!hooks_.exportBackup) return false;
    uint8_t* buf = static_cast<uint8_t*>(malloc(MAX_BACKUP_BYTES));
    if (!buf) return false;
    const size_t n = hooks_.exportBackup(hooks_.userCtx, buf, MAX_BACKUP_BYTES);
    if (n > 0) out.write(buf, n);
    free(buf);
    return n > 0;
  }

  void pollSerial(Print& out) {
    for (size_t consumed = 0; consumed < LINE_BYTES && Serial.available() > 0; ++consumed) {
      const int ch = Serial.read();
      if (ch < 0) return;
      if (ch != '\n') {
        if (lineLength_ == LINE_BYTES - 1 || ch == 0) lineDropped_ = true;
        if (!lineDropped_) line_[lineLength_++] = static_cast<char>(ch);
        continue;
      }
      const bool framed = lineLength_ >= 4 && std::memcmp(line_, "@WP ", 4) == 0;
      const size_t length = lineLength_;
      const bool dropped = lineDropped_;
      lineLength_ = 0;
      lineDropped_ = false;
      if (!framed) continue;
      if (dropped) {
        out.print("@WP ");
        error(out, "length");
      } else {
        handle(line_ + 4, length - 4, out, true);
      }
      return;
    }
  }

private:
  using Fields = wp_companion_detail::CommandFields;
  using Value = wp_companion_detail::Value;
  static constexpr uint32_t MAX_PACK_BYTES = 131072;
  static constexpr uint32_t MAX_BACKUP_BYTES = 8448;
  static constexpr uint8_t  BACKUP_UPLOAD_ID = 0xFE;
  static constexpr uint8_t MAX_WEAK_WORDS = 16;
  static constexpr uint16_t MAX_DAY_LOGS = 30;

  class CsvPrint : public Print {
  public:
    explicit CsvPrint(Print& out) : out_(out) {}

    size_t write(uint8_t byte) override { return write(&byte, 1); }

    size_t write(const uint8_t* data, size_t size) override {
      const size_t written = out_.write(data, size);
      if (written) last_ = data[written - 1];
      return written;
    }

    void finish() {
      if (last_ != '\n') out_.write('\n');
      out_.print("END_CSV\n");
    }

  private:
    Print& out_;
    uint8_t last_ = '\n';
  };

  struct Upload {
    File file;
    uint32_t size = 0;
    uint32_t expectedCrc = 0;
    uint32_t written = 0;
    uint32_t runningCrc = UINT32_MAX;
    uint32_t seq = 0;
    uint32_t lastCrc = 0;
    size_t lastSize = 0;
    uint8_t packId = 0;
  } upload_;

  CompanionHooks hooks_{};
  char line_[LINE_BYTES];
  size_t lineLength_ = 0;
  bool lineDropped_ = false;
  WeakWordItem weakBuf_[MAX_WEAK_WORDS]{};
  CompanionLogItem logBuf_[MAX_DAY_LOGS]{};

  static void error(Print& out, const char* code) {
    out.print("{\"ok\":false,\"err\":\"");
    out.print(code);
    out.print("\"}\n");
  }

  static void ok(Print& out) { out.print("{\"ok\":true}\n"); }

  template<typename T>
  static void numberField(Print& out, const char* key, T value) {
    out.print(key);
    out.print(value);
  }

  static bool parseFields(const char* json, size_t length, Fields& fields) {
    return json && length < LINE_BYTES && fields.parse(json, length);
  }

  static bool isCsv(const Value& cmd) {
    return cmd.quoted && (cmd.matches("EXPORT_CSV") || cmd.matches("EXPORT_CSV_IPA"));
  }

  void handle(const char* json, size_t length, Print& out, bool serial) {
    Fields fields;
    const bool parsed = parseFields(json, length, fields);
    const Value& cmd = fields[Fields::CMD];
    if (parsed && isCsv(cmd)) {
      CsvPrint csv(out);
      writeCsv(csv, cmd.matches("EXPORT_CSV_IPA"));
      csv.finish();
      return;
    }
    if (serial) out.print("@WP ");
    if (!parsed || !cmd.quoted) return error(out, "json");
    if (cmd.matches("PING")) {
      // Existing WebSerial pages require the numeric wire protocol version.
      out.print("{\"ok\":true,\"proto\":1,\"fw\":\"WordPet-4.0\","
                "\"caps\":[\"profile\",\"wpb3\",\"weak16\",\"ipa\",\"slots10\",\"studio\"]}\n");
      return;
    }
    if (cmd.matches("INFO")) return writeInfo(out);
    if (cmd.matches("PROFILE")) return writeProfileJson(out);
    if (cmd.matches("SYNC_TIME")) return syncTime(fields, out);
    if (cmd.matches("PACK_BEGIN")) return beginPack(fields, out);
    if (cmd.matches("PACK_CHUNK")) return chunkPack(fields, out);
    if (cmd.matches("PACK_END")) return endPack(out);
    if (cmd.matches("PACK_SELECT") || cmd.matches("SELECT_PACK")) return selectPack(fields, out);
    if (cmd.matches("PACK_DELETE") || cmd.matches("DELETE_PACK")) return deletePack(fields, out);
    if (cmd.matches("BACKUP_EXPORT")) return exportBackupBase64(out);
    if (cmd.matches("BACKUP_BEGIN")) return beginBackup(fields, out);
    if (cmd.matches("BACKUP_CHUNK")) return chunkPack(fields, out);
    if (cmd.matches("BACKUP_END")) return endBackup(out);
    error(out, "cmd");
  }

  void writeInfo(Print& out) {
    using wp_companion_detail::writeString;
    CompanionSnapshot s{};
    if (hooks_.getSnapshot) hooks_.getSnapshot(hooks_.userCtx, s);

    out.print("{\"ok\":true,\"snapshot\":{");
    numberField(out, "\"studyDay\":", s.studyDay);
    numberField(out, ",\"totalDays\":", s.totalDays);
    numberField(out, ",\"fish\":", s.fish);
    numberField(out, ",\"lv\":", s.lv);
    numberField(out, ",\"vocabCount\":", s.vocabCount);
    numberField(out, ",\"dueCount\":", s.dueCount);
    numberField(out, ",\"overdueCount\":", s.overdueCount);
    numberField(out, ",\"monstersTamed\":", s.monstersTamed);
    numberField(out, ",\"answered\":", s.answered);
    numberField(out, ",\"correct\":", s.correct);
    numberField(out, ",\"lastSyncEpoch\":", s.lastSyncEpoch);
    numberField(out, ",\"deviceEpoch\":", s.deviceEpoch);
    numberField(out, ",\"tzMin\":", s.tzMin);
    numberField(out, ",\"stage\":", s.stage);
    numberField(out, ",\"branch\":", s.branch);
    numberField(out, ",\"hunger\":", s.hunger);
    numberField(out, ",\"mood\":", s.mood);
    numberField(out, ",\"activePack\":", s.activePack);
    numberField(out, ",\"packMask\":", s.packMask);
    numberField(out, ",\"packSlotMask\":", s.packSlotMask);
    numberField(out, ",\"firstRoundSeen\":", s.firstRoundSeen);
    numberField(out, ",\"newPerDay\":", s.newPerDay);
    out.print(",\"slots\":[");
    for (uint8_t id = 0; id < TOTAL_PACK_SLOTS; ++id) {
      if (id) out.write(',');
      if (!(s.packSlotMask & (1u << id))) {
        out.print("null");
        continue;
      }
      const auto& slot = s.slots[id];
      out.print("{\"name\":");
      writeString(out, slot.name, sizeof(slot.name));
      numberField(out, ",\"wordCount\":", slot.wordCount);
      numberField(out, ",\"stars\":", slot.stars);
      out.write('}');
    }
    out.write(']');
    numberField(out, ",\"decoOwned\":", s.decoOwned);
    numberField(out, ",\"decoEquipped\":", s.decoEquipped);
    numberField(out, ",\"bossWins\":", s.bossWins);
    out.print(",\"packName\":");
    writeString(out, s.packName, sizeof(s.packName));
    out.print(",\"tempC\":");
    // Arduino Print emits "ovf" for finite values outside its number range.
    if (std::isfinite(s.tempC) && std::fabs(s.tempC) < 1e9f) out.print(s.tempC, 2);
    else out.print("null");
    numberField(out, ",\"lightAdc\":", s.lightAdc);
    out.print("},\"boxCounts\":[");
    for (uint8_t i = 0; i < 8; ++i) {
      if (i) out.write(',');
      out.print(s.boxCounts[i]);
    }
    out.print("],\"weakWords\":[");
    writeWeakWords(out);
    out.print("],\"logs\":[");
    writeLogs(out);
    out.print("]}\n");
  }

  void writeWeakWords(Print& out) {
    if (!hooks_.getWeakWords) return;
    std::memset(weakBuf_, 0, sizeof(weakBuf_));
    const uint8_t count = hooks_.getWeakWords(hooks_.userCtx, weakBuf_, MAX_WEAK_WORDS);
    for (uint8_t i = 0; i < count && i < MAX_WEAK_WORDS; ++i) {
      if (i) out.write(',');
      const WeakWordItem& word = weakBuf_[i];
      out.print("{\"en\":");
      wp_companion_detail::writeString(out, word.en, sizeof(word.en));
      out.print(",\"cnShort\":");
      wp_companion_detail::writeString(out, word.cnShort, sizeof(word.cnShort));
      numberField(out, ",\"box\":", word.box);
      numberField(out, ",\"lapses\":", word.lapses);
      out.write('}');
    }
  }

  void writeLogs(Print& out) {
    if (!hooks_.getDayLogs) return;
    std::memset(logBuf_, 0, sizeof(logBuf_));
    const uint16_t count = hooks_.getDayLogs(hooks_.userCtx, logBuf_, MAX_DAY_LOGS);
    for (uint16_t i = 0; i < count && i < MAX_DAY_LOGS; ++i) {
      if (i) out.write(',');
      const CompanionLogItem& log = logBuf_[i];
      numberField(out, "{\"studyDay\":", log.studyDay);
      numberField(out, ",\"epoch\":", log.epoch);
      numberField(out, ",\"answered\":", log.answered);
      numberField(out, ",\"correct\":", log.correct);
      numberField(out, ",\"newLearned\":", log.newLearned);
      numberField(out, ",\"promoted\":", log.promoted);
      out.write('}');
    }
  }

  void syncTime(const Fields& fields, Print& out) {
    uint32_t epoch;
    int16_t tz;
    if (!wp_companion_detail::readUnsigned(fields[Fields::EPOCH], epoch) ||
        !wp_companion_detail::readTimezone(fields[Fields::TZ_MIN], tz)) return error(out, "args");
    if (!hooks_.onSyncTime) return error(out, "unsupported");
    hooks_.onSyncTime(hooks_.userCtx, epoch, tz);
    numberField(out, "{\"ok\":true,\"epoch\":", epoch);
    numberField(out, ",\"tzMin\":", tz);
    out.print("}\n");
  }

  static bool readPackId(const Fields& fields, uint32_t& id, bool allowBuiltIn = false) {
    return wp_companion_detail::readUnsigned(fields[Fields::PACK_ID], id) &&
           id < TOTAL_PACK_SLOTS && (allowBuiltIn || id > 0);
  }

  static bool hasFileSize(const char* path, size_t size) {
    File file = LittleFS.open(path, "r");
    if (!file) return false;
    const bool ok = file.size() == size;
    file.close();
    return ok;
  }

  void cancelUpload() {
    if (!upload_.packId) return;
    upload_.file.close();
    if (upload_.packId == BACKUP_UPLOAD_ID) {
      LittleFS.remove("/state/restore.tmp");
    } else {
      char path[16];
      wp_vocab_detail::packPath(path, upload_.packId, "tmp");
      LittleFS.remove(path);
    }
    upload_ = {};
  }

  void beginPack(const Fields& fields, Print& out) {
    using wp_companion_detail::readUnsigned;
    uint32_t id, size, crc;
    if (!readPackId(fields, id) || !readUnsigned(fields[Fields::SIZE], size) ||
        !size || size > MAX_PACK_BYTES || !readUnsigned(fields[Fields::CRC32], crc, true)) {
      return error(out, "args");
    }
    cancelUpload();
    if (!LittleFS.begin(false, "/littlefs", 10, "spiffs") ||
        (!LittleFS.exists("/packs") && !LittleFS.mkdir("/packs"))) return error(out, "fs");
    char path[16];
    wp_vocab_detail::packPath(path, id, "tmp");
    upload_.file = LittleFS.open(path, "w");
    if (!upload_.file) return error(out, "fs");
    upload_.packId = id;
    upload_.size = size;
    upload_.expectedCrc = crc;
    ok(out);
  }

  void chunkPack(const Fields& fields, Print& out) {
    using namespace wp_companion_detail;
    if (!upload_.packId) return error(out, "state");
    uint8_t data[CHUNK_BYTES];
    size_t size;
    uint32_t seq, crc;
    if (!readUnsigned(fields[Fields::SEQ], seq) || !readUnsigned(fields[Fields::CRC], crc, true) ||
        !decodeBase64(fields[Fields::B64], data, size)) return error(out, "args");
    if (wpCrc32(data, size) != crc) return error(out, "crc");
    const bool duplicate = upload_.seq && seq == upload_.seq - 1 &&
                           crc == upload_.lastCrc && size == upload_.lastSize;
    if (!duplicate) {
      if (seq != upload_.seq) return error(out, "seq");
      if (size > upload_.size - upload_.written) return error(out, "size");
      if (upload_.file.write(data, size) != size) {
        cancelUpload();
        return error(out, "fs");
      }
      upload_.runningCrc = updateCrc(upload_.runningCrc, data, size);
      upload_.written += size;
      upload_.lastSize = size;
      upload_.lastCrc = crc;
      ++upload_.seq;
    }
    numberField(out, "{\"ok\":true,\"seq\":", seq);
    out.print("}\n");
  }

  // Keep a copy of the prior pack while the application checks the new one.
  static bool copyPack(const char* from, const char* to) {
    File input = LittleFS.open(from, "r");
    if (!input) return false;
    File output = LittleFS.open(to, "w");
    if (!output) {
      input.close();
      return false;
    }
    uint8_t buffer[256];
    const size_t size = input.size();
    size_t remaining = size;
    bool ok = true;
    while (remaining) {
      const size_t count = std::min(remaining, sizeof(buffer));
      if (input.read(buffer, count) != count || output.write(buffer, count) != count) {
        ok = false;
        break;
      }
      remaining -= count;
    }
    input.close();
    output.close();
    return ok && hasFileSize(to, size);
  }

  void endPack(Print& out) {
    const uint8_t id = upload_.packId;
    if (!id || id == BACKUP_UPLOAD_ID) return error(out, "state");
    if (upload_.written != upload_.size) return error(out, "size");
    if (~upload_.runningCrc != upload_.expectedCrc) {
      cancelUpload();
      return error(out, "crc");
    }

    upload_.file.close();
    char temp[16], finalPath[16], backup[16];
    wp_vocab_detail::packPath(temp, id, "tmp");
    wp_vocab_detail::packPath(finalPath, id, "wpk");
    wp_vocab_detail::packPath(backup, id, "bak");
    if (!hasFileSize(temp, upload_.size)) {
      cancelUpload();
      return error(out, "fs");
    }
    const bool savedCopy = hooks_.onPackReady && LittleFS.exists(finalPath);
    if (savedCopy && !copyPack(finalPath, backup)) {
      LittleFS.remove(backup);
      cancelUpload();
      return error(out, "fs");
    }
    // LittleFS rename over an existing file is atomic.
    if (!LittleFS.rename(temp, finalPath)) {
      if (savedCopy) LittleFS.remove(backup);
      cancelUpload();
      return error(out, "fs");
    }
    upload_ = {};
    if (hooks_.onPackReady && !hooks_.onPackReady(hooks_.userCtx, id, finalPath)) {
      const bool restored = savedCopy ? LittleFS.rename(backup, finalPath) : LittleFS.remove(finalPath);
      return error(out, restored ? "pack" : "fs");
    }
    if (savedCopy) LittleFS.remove(backup);
    numberField(out, "{\"ok\":true,\"packId\":", id);
    out.print("}\n");
  }

  void selectPack(const Fields& fields, Print& out) {
    uint32_t id;
    if (!readPackId(fields, id, true)) return error(out, "args");
    if (!hooks_.onSelectPack) return error(out, "unsupported");
    if (!hooks_.onSelectPack(hooks_.userCtx, id)) return error(out, "pack");
    numberField(out, "{\"ok\":true,\"activePack\":", id);
    out.print("}\n");
  }

  void deletePack(const Fields& fields, Print& out) {
    uint32_t id;
    if (!readPackId(fields, id)) return error(out, "args");
    if (upload_.packId == id) return error(out, "state");
    if (!hooks_.onDeletePack) return error(out, "unsupported");
    if (!hooks_.onDeletePack(hooks_.userCtx, id)) return error(out, "pack");
    ok(out);
  }

  static void encodeBase64Chunk(const uint8_t* data, size_t len, Print& out) {
    static constexpr char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < len; i += 3) {
      const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                         (i + 1 < len ? static_cast<uint32_t>(data[i + 1]) << 8 : 0u) |
                         (i + 2 < len ? static_cast<uint32_t>(data[i + 2]) : 0u);
      out.write(B64[(v >> 18) & 63]);
      out.write(B64[(v >> 12) & 63]);
      out.write(i + 1 < len ? B64[(v >> 6) & 63] : '=');
      out.write(i + 2 < len ? B64[v & 63] : '=');
    }
  }

  void exportBackupBase64(Print& out) {
    if (!hooks_.exportBackup) return error(out, "unsupported");
    uint8_t* buf = static_cast<uint8_t*>(malloc(MAX_BACKUP_BYTES));
    if (!buf) return error(out, "mem");
    const size_t n = hooks_.exportBackup(hooks_.userCtx, buf, MAX_BACKUP_BYTES);
    if (!n) {
      free(buf);
      return error(out, "backup");
    }
    const uint32_t crc = wpCrc32(buf, n);
    out.print("{\"ok\":true,\"size\":");
    out.print(static_cast<unsigned long>(n));
    out.print(",\"crc32\":");
    out.print(static_cast<unsigned long>(crc));
    out.print(",\"b64\":\"");
    encodeBase64Chunk(buf, n, out);
    out.print("\"}\n");
    free(buf);
  }

  void beginBackup(const Fields& fields, Print& out) {
    using wp_companion_detail::readUnsigned;
    uint32_t size, crc;
    if (!readUnsigned(fields[Fields::SIZE], size) || !size || size > MAX_BACKUP_BYTES ||
        !readUnsigned(fields[Fields::CRC32], crc, true)) {
      return error(out, "args");
    }
    cancelUpload();
    if (!LittleFS.begin(false, "/littlefs", 10, "spiffs") ||
        (!LittleFS.exists("/state") && !LittleFS.mkdir("/state"))) return error(out, "fs");
    upload_.file = LittleFS.open("/state/restore.tmp", "w");
    if (!upload_.file) return error(out, "fs");
    upload_.packId = BACKUP_UPLOAD_ID;
    upload_.size = size;
    upload_.expectedCrc = crc;
    ok(out);
  }

  void endBackup(Print& out) {
    if (upload_.packId != BACKUP_UPLOAD_ID) return error(out, "state");
    if (upload_.written != upload_.size) return error(out, "size");
    if (~upload_.runningCrc != upload_.expectedCrc) {
      cancelUpload();
      return error(out, "crc");
    }
    const size_t size = upload_.size;
    upload_.file.close();
    upload_ = {};

    if (!hooks_.restoreBackup) {
      LittleFS.remove("/state/restore.tmp");
      return error(out, "unsupported");
    }
    File f = LittleFS.open("/state/restore.tmp", "r");
    uint8_t* buf = static_cast<uint8_t*>(malloc(size));
    bool restored = false;
    if (f && buf && f.size() == size && f.read(buf, size) == size) {
      restored = hooks_.restoreBackup(hooks_.userCtx, buf, size);
    }
    if (f) f.close();
    if (buf) free(buf);
    LittleFS.remove("/state/restore.tmp");
    if (!restored) return error(out, "backup");
    ok(out);
  }
};
