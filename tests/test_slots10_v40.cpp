// g++ -std=c++17 -Wall -Wextra -Werror -IWordPet -Itests/fakes tests/test_slots10_v40.cpp
#define ARDUINO 1

#include <cassert>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "companion_proto.h"
#include "gameplay_v3.h"

static std::vector<uint8_t> testPack() {
  std::ifstream file("docs/books/primary.wpk", std::ios::binary);
  assert(file);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

static void testPackFiles(const std::vector<uint8_t>& pack) {
  VocabPackManager manager;
  assert(!manager.loadFromBuffer(pack.data(), pack.size(), 0));
  assert(!manager.loadFromBuffer(pack.data(), pack.size(), 11));
  assert(!manager.loadFromLittleFS(11) && !manager.deleteCustomPack(11));
  for (uint8_t id = 1; id <= 10; ++id) {
    const auto path = "/packs/p" + std::to_string(id) + ".wpk";
    assert(!manager.hasCustomPack(id));
    LittleFS.files[path] = pack;
    assert(manager.hasCustomPack(id));
    assert(manager.loadFromLittleFS(id) && manager.activePackId == id);
    assert(manager.loadFromBuffer(pack.data(), pack.size(), id));
    wp_vocab_detail::PackHeader header{};
    assert(manager.customPackHeader(id, header));
    assert(header.count == 646 && header.crc == manager.packCrc && std::strcmp(header.name, manager.packName) == 0);
  }
  LittleFS.files.at("/packs/p10.wpk").front() = 0;
  assert(!manager.loadFromLittleFS(10));
  assert(manager.deleteCustomPack(10) && !manager.hasCustomPack(10) && manager.hasCustomPack(1));
}

static void testSlotState() {
  constexpr uint16_t count = 4;
  constexpr uint32_t crc = 12345;
  StorageV2 storage;
  WordPetEngine engine;
  assert(storage.load(engine, count, crc, 0, 0) == LOAD_FRESH);

  for (uint8_t id = 0; id <= 10; ++id) {
    if (id) {
      const auto status = storage.loadPackWords(engine, count, crc, id, false);
      if (id >= 4) assert(status == LOAD_FRESH);  // Same CRC in slot 0 must never seed the new slots.
    }
    engine.cfg.activePack = id;
    engine.words[0] = {uint16_t(100 + id), uint8_t(id % 7 + 1), id, 1};
    assert(storage.flush(engine, crc, id, true));
    assert(LittleFS.exists(("/state/p" + std::to_string(id) + ".bin").c_str()));
  }

  StorageV2 reboot;
  assert(reboot.savedActivePack(false) == 10 && reboot.savedActivePack(true) == 9);
  assert(reboot.load(engine, count, crc, 20, 10) == LOAD_OK);
  assert(engine.cfg.activePack == 10 && engine.words[0].lapses == 10);
  assert(reboot.load(engine, count, crc, 20, 9) == LOAD_OK);
  assert(engine.cfg.activePack == 9 && engine.words[0].lapses == 9);
  for (uint8_t id = 0; id <= 10; ++id) {
    assert(reboot.loadPackWords(engine, count, crc, id, false) == LOAD_OK);
    assert(engine.words[0].dueDay == 100 + id && engine.words[0].lapses == id);
    wp_growth::ShelfStats stats{};
    assert(reboot.countSlotBoxes(id, count, crc, stats));
    assert(stats.seen == 1 && stats.rare == (id % 7 + 1 >= 6));
  }
  wp_growth::ShelfStats stats{};
  engine.cfg.activePack = 11;
  assert(!reboot.flush(engine, crc, 21, true));
  assert(reboot.load(engine, count, crc, 21, 11) == LOAD_CORRUPT);
  assert(reboot.loadPackWords(engine, count, crc, 11, false) == LOAD_CORRUPT);
  assert(!reboot.countSlotBoxes(11, count, crc, stats));
  assert(reboot.loadPackWords(engine, count, crc, 0, false) == LOAD_OK);
  assert(engine.words[0].dueDay == 100 && engine.words[0].lapses == 0);
}

static void testLegacyShelf() {
  static_assert(sizeof(GameplaySaveV35) == 51 && sizeof(GrowthSaveV36) == 67);
  static_assert(offsetof(GameplaySaveV35, slotBox2) == 16 && offsetof(GameplaySaveV35, slotBox4) == 24 &&
                offsetof(GameplaySaveV35, slotBox5) == 32);
  GameplaySaveV35 gameplay{};
  GrowthSaveV36 growth{};
  wp_growth::ShelfStats stats{};
  stats.count(7, true, true);
  bool gameplayDirty = false, growthDirty = false;
  wp_storage_detail::syncLegacyShelfStats(gameplay, growth, 3, stats, 1, gameplayDirty, growthDirty);
  assert(gameplayDirty && growthDirty && gameplay.slotBox2[3] == 1 && gameplay.slotBox4[3] == 1 &&
         gameplay.slotBox5[3] == 1 && growth.starBits == (7u << 9));

  const auto originalGameplay = gameplay;
  const auto originalGrowth = growth;
  gameplayDirty = growthDirty = false;
  for (uint8_t slot = 4; slot <= 10; ++slot) {
    wp_storage_detail::syncLegacyShelfStats(gameplay, growth, slot, stats, 1, gameplayDirty, growthDirty);
  }
  assert(!gameplayDirty && !growthDirty);
  assert(std::memcmp(&originalGameplay, &gameplay, sizeof(gameplay)) == 0);
  assert(std::memcmp(&originalGrowth, &growth, sizeof(growth)) == 0);
}

class StringPrint : public Print {
public:
  std::string text;
  size_t write(uint8_t byte) override {
    text.push_back(static_cast<char>(byte));
    return 1;
  }
};

static std::string command(CompanionProto& proto, const char* json) {
  StringPrint output;
  proto.handleCommandJson(json, output);
  return output.text;
}

static void testProtocol() {
  CompanionProto proto;
  CompanionHooks hooks{};
  hooks.onSelectPack = [](void*, uint8_t id) { return id == 0 || id == 10; };
  hooks.onDeletePack = [](void*, uint8_t id) { return id == 10; };
  hooks.getSnapshot = [](void*, CompanionSnapshot& snapshot) {
    snapshot.packSlotMask = (1u << 10) | 1;
    snapshot.slots[0] = {"Built-in", 600, 0};
    snapshot.slots[10] = {"Primary", 646, 7};
  };
  proto.setHooks(hooks);
  const auto ping = command(proto, R"({"cmd":"PING"})");
  assert(ping.find(R"("proto":1,"fw":"WordPet-4.0")") != std::string::npos);
  assert(ping.find(R"("slots10","studio")") != std::string::npos);
  const auto info = command(proto, R"({"cmd":"INFO"})");
  assert(info.find(R"("packSlotMask":1025)") != std::string::npos);
  assert(info.find(R"(null,{"name":"Primary","wordCount":646,"stars":7}])") != std::string::npos);
  const std::string args = "{\"ok\":false,\"err\":\"args\"}\n";
  const std::string ok = "{\"ok\":true}\n";
  assert(command(proto, R"({"cmd":"PACK_SELECT","packId":0})") == "{\"ok\":true,\"activePack\":0}\n");
  assert(command(proto, R"({"cmd":"SELECT_PACK","packId":10})") == "{\"ok\":true,\"activePack\":10}\n");
  assert(command(proto, R"({"cmd":"PACK_SELECT","packId":11})") == args);
  assert(command(proto, R"({"cmd":"DELETE_PACK","packId":10})") == ok);
  assert(command(proto, R"({"cmd":"PACK_DELETE","packId":11})") == args);
  assert(command(proto, R"({"cmd":"PACK_DELETE","packId":0})") == args);
  assert(command(proto, R"({"cmd":"PACK_BEGIN","packId":11,"size":32,"crc32":0})") == args);
  assert(command(proto, R"({"cmd":"PACK_BEGIN","packId":0,"size":32,"crc32":0})") == args);
  assert(command(proto, R"({"cmd":"PACK_BEGIN","packId":10,"size":32,"crc32":0})") == ok);
  assert(LittleFS.exists("/packs/p10.tmp") && !LittleFS.exists("/packs/p1.tmp"));
}

int main() {
  testPackFiles(testPack());
  testSlotState();
  testLegacyShelf();
  testProtocol();
  std::puts("WordPet 4.0: 10 custom slots, isolated storage and legacy layout tests passed.");
}
