#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <type_traits>

// Minimal Arduino interfaces for the protocol's host build. These cases do not use files.
class Print {
public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t byte) = 0;
  virtual size_t write(const uint8_t* data, size_t length) {
    for (size_t i = 0; i < length; ++i) write(data[i]);
    return length;
  }
  void print(const char* text) {
    while (*text) write(static_cast<uint8_t>(*text++));
  }
  template<class T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
  void print(T value) { print(std::to_string(value).c_str()); }
  void print(double value, int decimals) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    print(buf);
  }
};

struct File {
  explicit operator bool() const { return false; }
  size_t size() const { return 0; }
  size_t read(uint8_t*, size_t) { return 0; }
  size_t write(const uint8_t*, size_t) { return 0; }
  void close() {}
};

static struct {
  File open(const char*, const char*) { return {}; }
  bool begin(bool, const char*, int, const char*) { return false; }
  bool exists(const char*) { return false; }
  bool mkdir(const char*) { return false; }
  bool remove(const char*) { return false; }
  bool rename(const char*, const char*) { return false; }
} LittleFS;

static struct {
  std::string input;
  size_t offset = 0;
  int available() const { return static_cast<int>(input.size() - offset); }
  int read() { return available() ? static_cast<uint8_t>(input[offset++]) : -1; }
} Serial;

#include "companion_proto.h"

namespace {

class StringPrint : public Print {
public:
  std::string value;
  size_t write(uint8_t byte) override {
    value.push_back(static_cast<char>(byte));
    return 1;
  }
};

std::string command(CompanionProto& proto, const char* json) {
  StringPrint out;
  proto.handleCommandJson(json, out);
  return out.value;
}

std::string serialCommand(CompanionProto& proto, const char* line) {
  Serial.input = line;
  Serial.offset = 0;
  StringPrint out;
  proto.pollSerial(out);
  assert(!Serial.available());
  return out.value;
}

void testPing() {
  CompanionProto proto;
  const char* expected = "{\"ok\":true,\"proto\":1,\"fw\":\"WordPet-4.0\","
                         "\"caps\":[\"profile\",\"wpb3\",\"weak16\",\"ipa\",\"slots10\",\"studio\"]}\n";
  assert(command(proto, R"({"cmd":"PING"})") == expected);
  assert(serialCommand(proto, "boot noise\n@WP {\"cmd\":\"PING\"}\r\n") ==
         std::string("@WP ") + expected);
}

void testCsvModes() {
  CompanionHooks hooks{};
  hooks.streamCsv = [](void*, Print& out, bool ipa) {
    out.print(ipa ? "en,pos,cnShort,box,lapses,dueDay,ipa\r\n" : "en,pos,cnShort,box,lapses,dueDay\r\n");
  };
  CompanionProto proto;
  proto.setHooks(hooks);
  const std::string header = "en,pos,cnShort,box,lapses,dueDay";
  const char* legacy = R"({"cmd":"EXPORT_CSV"})";
  const char* withIpa = R"({"cmd":"EXPORT_CSV_IPA"})";
  assert(CompanionProto::isCsvCommand(legacy, std::strlen(legacy)));
  assert(CompanionProto::isCsvCommand(withIpa, std::strlen(withIpa)));
  assert(command(proto, legacy) == header + "\r\nEND_CSV\n");
  assert(command(proto, withIpa) == header + ",ipa\r\nEND_CSV\n");
  StringPrint http;
  proto.writeCsv(http);
  assert(http.value == header + "\r\n");
}

void testProfile() {
  CompanionProfile data{};
  data.gp = UINT32_MAX;
  data.companionDays = UINT16_MAX;
  data.perfectStreak = 7;
  data.bestPerfectStreak = 30;
  data.shields = 2;
  data.fishToday = 30;
  data.fishVault = UINT16_MAX;
  data.plaqueLevel = UINT32_MAX;
  data.eggProgress = 90;
  data.starBits = 4095;
  data.accOwned = 4095;
  data.accEquip[0] = 11;
  data.accEquip[1] = 12;
  data.skinOwned = 127;
  data.skinEquipped = 6;
  data.treasureOwned = UINT16_MAX;
  data.badgeBits = UINT16_MAX;
  data.shards = 5;
  data.dust = 4;
  data.boxesPending = 20;
  data.boxesOpened = UINT16_MAX;
  data.questBits = 7;
  data.lightTouchOn = true;
  data.recallOn = false;
  data.tempValid = true;
  data.tempC10 = -195;

  CompanionHooks hooks{};
  hooks.userCtx = &data;
  hooks.getProfile = [](void* ctx, CompanionProfile& out) {
    out = *static_cast<CompanionProfile*>(ctx);
    return true;
  };
  CompanionProto proto(hooks);
  const std::string expected =
      "{\"ok\":true,\"profile\":{\"gp\":4294967295,\"companionDays\":65535,\"perfectStreak\":7,"
      "\"bestPerfectStreak\":30,\"shields\":2,\"fishToday\":30,\"fishVault\":65535,"
      "\"plaqueLevel\":4294967295,\"eggProgress\":90,\"starBits\":4095,\"accOwned\":4095,"
      "\"accEquip\":[11,12],\"skinOwned\":127,\"skinEquipped\":6,\"treasureOwned\":65535,"
      "\"badgeBits\":65535,\"shards\":5,\"dust\":4,\"boxesPending\":20,\"boxesOpened\":65535,"
      "\"questBits\":7,\"lightTouchOn\":true,\"recallOn\":false,\"tempValid\":true,\"tempC10\":-195}}\n";
  assert(command(proto, R"({"cmd":"PROFILE"})") == expected);
  assert(serialCommand(proto, "@WP {\"cmd\":\"PROFILE\"}\n") == "@WP " + expected);
  StringPrint httpResponse;
  proto.writeProfileJson(httpResponse);
  assert(httpResponse.value == expected);

  data = {};
  data.recallOn = true;
  const auto empty = command(proto, R"({"cmd":"PROFILE"})");
  assert(empty.find("\"gp\":0,\"companionDays\":0") != std::string::npos);
  assert(empty.find("\"accEquip\":[0,0]") != std::string::npos);
  assert(empty.find("\"lightTouchOn\":false,\"recallOn\":true,\"tempValid\":false,\"tempC10\":0") != std::string::npos);
}

void testUnavailableProfile() {
  CompanionProto proto;
  assert(command(proto, R"({"cmd":"PROFILE"})") == "{\"ok\":false,\"err\":\"unsupported\"}\n");
  assert(command(proto, R"({"cmd":"PROFILE_EXTRA"})") == "{\"ok\":false,\"err\":\"cmd\"}\n");
  CompanionHooks hooks{};
  hooks.getProfile = [](void*, CompanionProfile&) { return false; };
  proto.setHooks(hooks);
  assert(command(proto, R"({"cmd":"PROFILE"})") == "{\"ok\":false,\"err\":\"profile\"}\n");
}

void testInfoSyncTimestamps() {
  uint32_t now = 0;
  CompanionHooks hooks{};
  hooks.userCtx = &now;
  hooks.getSnapshot = [](void* ctx, CompanionSnapshot& out) {
    out.lastSyncEpoch = 1700000000;
    out.deviceEpoch = *static_cast<uint32_t*>(ctx);
    out.tzMin = 480;
    out.packMask = 11;
  };
  CompanionProto proto(hooks);
  assert(command(proto, R"({"cmd":"INFO"})").find(
             "\"lastSyncEpoch\":1700000000,\"deviceEpoch\":0,\"tzMin\":480") != std::string::npos);
  now = 1700000580;
  const auto info = command(proto, R"({"cmd":"INFO"})");
  assert(info.find("\"lastSyncEpoch\":1700000000,\"deviceEpoch\":1700000580") != std::string::npos);
  assert(info.find("\"activePack\":0,\"packMask\":11") != std::string::npos);
}

}  // namespace

int main() {
  testPing();
  testCsvModes();
  testProfile();
  testUnavailableProfile();
  testInfoSyncTimestamps();
  std::puts("test_companion_v38: PASS");
}
