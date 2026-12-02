#include <cassert>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

#include "commercial_v40.h"

using namespace wp_commercial;

void testConfig() {
  static_assert(sizeof(ConfigSaveV40) == 24);
  static_assert(offsetof(ConfigSaveV40, ver) == 0);
  static_assert(offsetof(ConfigSaveV40, flags) == 1);
  static_assert(offsetof(ConfigSaveV40, petNameId) == 2);
  static_assert(offsetof(ConfigSaveV40, reserved) == 3);
  ConfigSaveV40 config;
  assert(validConfig(config) && config.flags == 0 && config.petNameId == 0);
  for (uint8_t byte : config.reserved) assert(byte == 0);
  config.flags = FTUE_DONE | FOCUS_MODE;
  config.petNameId = PET_NAME_COUNT - 1;
  assert(validConfig(config));
  config.petNameId = PET_NAME_COUNT;
  assert(!validConfig(config));
  config.petNameId = 0;
  config.flags |= 0x80;
  assert(!validConfig(config));
  config.flags = 0;
  config.ver = 2;
  assert(!validConfig(config));
  assert(initialConfig(true, 0).flags == FTUE_DONE);
  assert(initialConfig(false, 1).flags == FTUE_DONE);
  assert(initialConfig(false, 0).flags == 0);
}

void testBookPlan() {
  const auto normal = estimateBookPlan(600, 37, 16, 5, 10);
  assert(normal.unseen == 563 && normal.due == 16);
  assert(!normal.pausedForReview && normal.learningDays == 57);

  const auto paused = estimateBookPlan(600, 37, 300, 0, 10);
  assert(paused.pausedForReview && paused.learningDays == 0 && paused.due == 300);
  assert(estimateBookPlan(600, 37, 0, 0, 10).pausedForReview);

  const auto completed = estimateBookPlan(600, 600, 55, 0, 10);
  assert(completed.unseen == 0 && completed.learningDays == 0 && !completed.pausedForReview);
  assert(estimateBookPlan(5, 6, 0, 0, 5).unseen == 0);
  assert(estimateBookPlan(9, 1, 0, 1, 0).learningDays == 8);
  assert(estimateBookPlan(UINT16_MAX, 0, 0, 1, 20).learningDays == 3277);
}

void testNavigation() {
  assert(practiceCount(false) == 7 && practiceCount(true) == 3);
  const PracticeItem expected[] = {
    FLASHCARDS, WEAK_FIVE, FREE_PRACTICE, WEEKLY_BOSS, TRUE_FALSE, SYLLABLES, MULTIPLAYER
  };
  for (uint8_t row = 0; row < practiceCount(false); ++row) {
    assert(practiceItem(row, false) == expected[row]);
    assert(practiceItem(row, true) == (row < 3 ? expected[row] : PRACTICE_COUNT));
  }
  assert(practiceItem(255, false) == PRACTICE_COUNT);
  assert(SOUND == 0 && SWITCH_BOOK == 1 && RESET == SETTINGS_COUNT - 1 && ABOUT == RESET - 1);
}

void testResetConfirmation() {
  ResetConfirmation reset;
  assert(!reset.selected());
  assert(!reset.update(true, true, 10));
  assert(!reset.update(true, false, 1510));
  reset.select(true);
  assert(reset.selected());
  assert(!reset.update(true, false, 3010)); // A was already held before selecting.
  assert(!reset.update(false, false, 3020));
  assert(!reset.update(true, true, 3030));
  assert(!reset.update(true, false, 4529));
  assert(reset.heldMs(4529) == 1499);
  assert(!reset.update(false, false, 4530)); // Releasing cancels the hold.
  assert(!reset.update(true, true, 4540));
  reset.select(false);
  assert(!reset.update(true, false, 6040));
  reset.select(true);
  assert(!reset.update(true, true, UINT32_MAX - 1000));
  assert(!reset.update(true, false, 498));
  assert(reset.update(true, false, 499)); // Millisecond rollover.
  assert(!reset.selected() && !reset.update(true, false, 500));
}

struct Partition {
  std::string type, subtype;
  uint32_t offset, size;
};

std::map<std::string, Partition> readPartitions(const char* path) {
  std::ifstream file(path);
  assert(file && "Run from the repository root");
  std::map<std::string, Partition> partitions;
  std::string line;
  while (std::getline(file, line)) {
    if (line.find_first_not_of(" \t\r") == std::string::npos || line[0] == '#') continue;
    std::istringstream row(line);
    std::string columns[5];
    for (auto& value : columns) {
      assert(std::getline(row, value, ','));
      const size_t start = value.find_first_not_of(" \t");
      assert(start != std::string::npos);
      value = value.substr(start, value.find_last_not_of(" \t") - start + 1);
    }
    const auto result = partitions.emplace(
        columns[0], Partition{columns[1], columns[2], static_cast<uint32_t>(std::stoul(columns[3], nullptr, 0)),
                              static_cast<uint32_t>(std::stoul(columns[4], nullptr, 0))});
    assert(result.second);
  }
  return partitions;
}

void testPartitionLayout(const char* coreDefault) {
  const auto table = readPartitions("WordPet/partitions.csv");
  const auto check = [&](const char* name, const char* type, const char* subtype, uint32_t offset, uint32_t size) {
    const auto& partition = table.at(name);
    assert(partition.type == type && partition.subtype == subtype);
    assert(partition.offset == offset && partition.size == size);
  };
  assert(table.size() == 5);
  check("nvs", "data", "nvs", 0x9000, 0x5000);
  check("otadata", "data", "ota", 0xe000, 0x2000);
  check("app0", "app", "ota_0", 0x10000, 0x280000);
  check("spiffs", "data", "spiffs", 0x290000, 0x160000);
  check("coredump", "data", "coredump", 0x3f0000, 0x10000);
  assert(table.at("app0").offset + table.at("app0").size == table.at("spiffs").offset);
  if (coreDefault) {
    const auto defaults = readPartitions(coreDefault);
    for (const char* name : {"nvs", "otadata", "spiffs", "coredump"}) {
      const auto& original = defaults.at(name);
      check(name, original.type.c_str(), original.subtype.c_str(), original.offset, original.size);
    }
    assert(table.at("app0").offset == defaults.at("app0").offset);
    assert(table.at("app0").size == defaults.at("app0").size + defaults.at("app1").size);
  }
}

int main(int argc, char** argv) {
  testConfig();
  testBookPlan();
  testNavigation();
  testResetConfirmation();
  testPartitionLayout(argc == 2 ? argv[1] : nullptr);
  std::cout << "PASS: v4.0 config, book plan, navigation, reset confirmation and partition layout\n";
}
