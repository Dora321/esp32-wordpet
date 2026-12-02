#pragma once

#include "growth_v36.h"
#include "vocab_pack.h"

#include <cstring>

inline uint32_t wpCrc32(const uint8_t* data, std::size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0);
    }
  }
  return ~crc;
}

struct __attribute__((packed)) WordStateFileHeader {
  char magic[4];
  uint16_t count;
  uint32_t packCrc;
  uint32_t dataCrc;
};
static_assert(sizeof(WordStateFileHeader) == 14, "Word-state file header must be 14 bytes");

namespace wp_storage_detail {

// The v3.5 counters and v3.6 star mask are persisted for slots 0 through 3.
inline constexpr bool legacyShelfSlot(uint8_t slot) { return slot < 4; }

template<class GameplaySave>
void syncLegacyShelfStats(GameplaySave& save, GrowthSaveV36& growth, uint8_t slot,
                          const wp_growth::ShelfStats& stats, uint16_t count,
                          bool& gameplayDirty, bool& growthDirty) {
  if (!legacyShelfSlot(slot)) return;
  gameplayDirty |= save.slotBox2[slot] != stats.box2 || save.slotBox4[slot] != stats.box4 ||
                   save.slotBox5[slot] != stats.box5;
  save.slotBox2[slot] = stats.box2;
  save.slotBox4[slot] = stats.box4;
  save.slotBox5[slot] = stats.box5;
  const uint16_t oldStars = growth.starBits;
  wp_growth::updateStars(growth, slot, stats.stars(count));
  growthDirty |= growth.starBits != oldStars;
}
inline constexpr std::size_t DATA_OFFSET = sizeof(WordStateFileHeader);
inline constexpr std::size_t DATA_CRC_OFFSET = offsetof(WordStateFileHeader, dataCrc);

inline uint16_t readLe16(const uint8_t* bytes) {
  return static_cast<uint16_t>(bytes[0] | (static_cast<uint16_t>(bytes[1]) << 8));
}

inline uint32_t readLe32(const uint8_t* bytes) {
  return readLe16(bytes) | (static_cast<uint32_t>(readLe16(bytes + 2)) << 16);
}

inline void writeLe16(uint8_t* bytes, uint16_t value) {
  bytes[0] = static_cast<uint8_t>(value);
  bytes[1] = static_cast<uint8_t>(value >> 8);
}

inline void writeLe32(uint8_t* bytes, uint32_t value) {
  writeLe16(bytes, static_cast<uint16_t>(value));
  writeLe16(bytes + 2, static_cast<uint16_t>(value >> 16));
}
}  // namespace wp_storage_detail

inline constexpr std::size_t wordStateFileSize(uint16_t count) {
  return sizeof(WordStateFileHeader) + sizeof(WordState) * count;
}

inline std::size_t serializeWordStates(const WordState* states, uint16_t count, uint32_t packCrc,
                                       uint8_t* out, std::size_t capacity) {
  using namespace wp_storage_detail;
  const std::size_t size = wordStateFileSize(count);
  if (!out || (count && !states) || count > WP_MAX_WORDS || capacity < size) return 0;
  std::memcpy(out, "WPS1", 4);
  writeLe16(out + 4, count);
  writeLe32(out + 6, packCrc);
  // Encode fields explicitly so neither bitfield order nor host endianness defines the file format.
  uint8_t* bytes = out + DATA_OFFSET;
  for (uint16_t i = 0; i < count; ++i, bytes += sizeof(WordState)) {
    writeLe16(bytes, states[i].dueDay);
    bytes[2] = static_cast<uint8_t>(states[i].box | (states[i].lapses << 3));
    bytes[3] = states[i].hist;
  }
  writeLe32(out + DATA_CRC_OFFSET, wpCrc32(out + DATA_OFFSET, size - DATA_OFFSET));
  return size;
}

inline bool validateWordStateFile(const uint8_t* data, std::size_t size,
                                  uint16_t expectedCount, uint32_t expectedPackCrc,
                                  const uint32_t* requiredWordCrc = nullptr) {
  using namespace wp_storage_detail;
  return data && expectedCount <= WP_MAX_WORDS && size == wordStateFileSize(expectedCount) &&
         std::memcmp(data, "WPS1", 4) == 0 && readLe16(data + 4) == expectedCount &&
         readLe32(data + 6) == expectedPackCrc &&
         (!requiredWordCrc || readLe32(data + DATA_CRC_OFFSET) == *requiredWordCrc) &&
         readLe32(data + DATA_CRC_OFFSET) == wpCrc32(data + DATA_OFFSET, size - DATA_OFFSET);
}

namespace wp_storage_detail {
inline uint32_t wordDataCrc(const uint8_t* data) { return readLe32(data + DATA_CRC_OFFSET); }

inline bool newerGeneration(uint32_t a, uint32_t b) {
  return a != 0 && (b == 0 || (a != b && a - b < 0x80000000u));
}

template<class Snapshot, class MatchWords>
const Snapshot* findMatchingSnapshot(const Snapshot (&slots)[2], uint8_t slot, uint16_t count,
                                     uint32_t packCrc, MatchWords matchWords) {
  const unsigned latest = newerGeneration(slots[1].generation, slots[0].generation) ? 1 : 0;
  for (unsigned index : {latest, latest ^ 1u}) {
    const Snapshot& candidate = slots[index];
    if (candidate.generation && candidate.cfg.activePack == slot &&
        candidate.count == count && candidate.packCrc == packCrc && matchWords(candidate.wordCrc)) {
      return &candidate;
    }
  }
  return nullptr;
}
}  // namespace wp_storage_detail

inline bool deserializeWordStates(const uint8_t* data, std::size_t size, uint16_t expectedCount,
                                  uint32_t expectedPackCrc, WordState* out) {
  if ((expectedCount && !out) || !validateWordStateFile(data, size, expectedCount, expectedPackCrc)) {
    return false;
  }
  const uint8_t* bytes = data + wp_storage_detail::DATA_OFFSET;
  for (uint16_t i = 0; i < expectedCount; ++i, bytes += sizeof(WordState)) {
    out[i].dueDay = wp_storage_detail::readLe16(bytes);
    out[i].box = bytes[2] & 7;
    out[i].lapses = bytes[2] >> 3;
    out[i].hist = bytes[3];
  }
  return true;
}

inline bool deserializeWordStatesWithFallback(const uint8_t* primary, std::size_t primarySize,
                                              const uint8_t* backup, std::size_t backupSize,
                                              uint16_t count, uint32_t packCrc, WordState* out) {
  return deserializeWordStates(primary, primarySize, count, packCrc, out) ||
         deserializeWordStates(backup, backupSize, count, packCrc, out);
}

class WordPetSaveBatch {
public:
  uint16_t dirtyCount = 0;
  uint32_t lastSaveMs = 0;

  void markDirty() {
    if (dirtyCount < std::numeric_limits<uint16_t>::max()) ++dirtyCount;
  }

  bool shouldFlush(uint32_t nowMs, bool force = false) const {
    return force || dirtyCount >= 10 || (dirtyCount > 0 && nowMs - lastSaveMs >= 60000);
  }

  void saved(uint32_t nowMs) {
    dirtyCount = 0;
    lastSaveMs = nowMs;
  }
};

#ifdef ARDUINO
#include <LittleFS.h>
#include <Preferences.h>
#include <esp_partition.h>
#include <nvs.h>

#include <cstdio>
#include <memory>
#include <new>
#endif

enum LoadStatus : uint8_t { LOAD_OK, LOAD_FRESH, LOAD_OOM, LOAD_CORRUPT };

#ifdef ARDUINO
class StorageV2 : public WordPetSaveBatch {
public:
  bool begin() {
    if (!mounted_) mounted_ = LittleFS.begin(false, "/littlefs", 10, "spiffs");
    if (!mounted_ && !factoryCheckDone_) {
      factoryCheckDone_ = true;
      if (confirmFactoryBlank()) {
        mounted_ = LittleFS.format() && LittleFS.begin(false, "/littlefs", 10, "spiffs");
      }
    }
    return mounted_;
  }

  // 0xFF means there is no older snapshot to try.
  uint8_t savedActivePack(bool previous) {
    Preferences prefs;
    if (!prefs.begin("wp2", true)) return previous ? 0xFF : 0;
    const bool hasSnapshots = readSnapshots(prefs);
    const unsigned latest = wp_storage_detail::newerGeneration(slots_[1].generation, slots_[0].generation) ? 1 : 0;
    const Snapshot& snapshot = slots_[previous ? latest ^ 1u : latest];
    uint8_t pack = previous ? 0xFF : 0;
    if (snapshot.generation && snapshot.cfg.activePack < TOTAL_PACK_SLOTS) {
      pack = snapshot.cfg.activePack;
    } else if (!previous && !hasSnapshots && prefs.getUChar("schema", 0) == SCHEMA) {
      CfgSaveV2 cfg{};
      if (readBlob(prefs, "cfg", cfg) && cfg.activePack < TOTAL_PACK_SLOTS) pack = cfg.activePack;
    }
    prefs.end();
    return pack;
  }

  bool loadedExisting() const { return loadedExisting_; }

  LoadStatus load(WordPetEngine& engine, uint16_t count, uint32_t packCrc, uint32_t nowMs, uint8_t slot) {
    loadedExisting_ = false;
    if (count > WP_MAX_WORDS || slot >= TOTAL_PACK_SLOTS || !begin()) return LOAD_CORRUPT;
    Preferences prefs;
    bool hasSnapshots = false;
    bool hasGlobal = false;
    bool hasLegacySchema = false;
    if (prefs.begin("wp2", true)) {
      hasSnapshots = readSnapshots(prefs);
      hasGlobal = hasSaveKeys(prefs);
      next_ = {};
      hasLegacySchema = !prefs.isKey("state0") && !prefs.isKey("state1") &&
                        prefs.getUChar("schema", 0) == SCHEMA && readSchemaBlobs(prefs, next_);
      prefs.end();
    } else if (!namespaceMissing("wp2")) {
      return LOAD_CORRUPT;
    }
    if (hasGlobal) {
      const std::size_t size = wordStateFileSize(count);
      std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[size]);
      if (!data) return LOAD_OOM;
      SaveLocation loc = NONE;
      const Snapshot* match = hasSnapshots
          ? wp_storage_detail::findMatchingSnapshot(slots_, slot, count, packCrc, [&](uint32_t wordCrc) {
              return findPackFile(slot, count, packCrc, data.get(), loc, &wordCrc);
            })
          : nullptr;
      // Schema 2 initially stored the global blobs without a generation or word CRC.
      if (!match && hasLegacySchema && next_.cfg.activePack == slot &&
          findPackFile(slot, count, packCrc, data.get(), loc)) match = &next_;
      if (match) {
        active_ = *match;
        engine.reset(count);
        applySnapshot(engine, active_);
        deserializeWordStates(data.get(), size, count, packCrc, engine.words);
        loadedExisting_ = true;
        saved(nowMs);
        return LOAD_OK;
      }
      return LOAD_CORRUPT;
    }

    for (uint8_t i = 0; i < TOTAL_PACK_SLOTS; ++i) {
      if (slotHasFiles(i)) return LOAD_CORRUPT;
    }
    if (LittleFS.exists("/log/days.bin")) return LOAD_CORRUPT;
    const LoadStatus legacy = loadLegacy(engine, count);
    if (legacy == LOAD_OOM || legacy == LOAD_CORRUPT) return legacy;
    loadedExisting_ = legacy == LOAD_OK;
    if (legacy == LOAD_FRESH) engine.reset(count);
    engine.cfg.activePack = slot;
    markDirty();
    return legacy;
  }

  // Switching books retains global progress and only loads the destination's word states.
  LoadStatus loadPackWords(WordPetEngine& engine, uint16_t count, uint32_t packCrc,
                           uint8_t slot, bool replacingPack) {
    if (count > WP_MAX_WORDS || slot >= TOTAL_PACK_SLOTS || !begin()) return LOAD_CORRUPT;
    const std::size_t size = wordStateFileSize(count);
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[size]);
    if (!data) return LOAD_OOM;
    SaveLocation loc = NONE;
    const bool found = findPackFile(slot, count, packCrc, data.get(), loc);
    if (!found && !replacingPack && slotHasFiles(slot)) return LOAD_CORRUPT;
    engine.reset(count);
    if (found) deserializeWordStates(data.get(), size, count, packCrc, engine.words);
    return found ? LOAD_OK : LOAD_FRESH;
  }

  bool flush(const WordPetEngine& engine, uint32_t packCrc, uint32_t nowMs, bool force = false) {
    if (!shouldFlush(nowMs, force)) return true;
    const uint16_t count = engine.vocabCount;
    const uint8_t slot = engine.cfg.activePack;
    if (count > WP_MAX_WORDS || slot >= TOTAL_PACK_SLOTS || !begin() ||
        (!LittleFS.exists("/state") && !LittleFS.mkdir("/state"))) return false;
    Preferences prefs;
    if (!prefs.begin("wp2", false)) return false;

    const std::size_t size = wordStateFileSize(count);
    const bool preserveActive = active_.generation && active_.cfg.activePack == slot;
    const std::size_t bufferSize = preserveActive ? std::max(size, wordStateFileSize(active_.count)) : size;
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[bufferSize]);
    if (!data) {
      prefs.end();
      return false;
    }

    SaveLocation location = NONE;
    if (preserveActive) {
      const uint32_t activeWordCrc = active_.wordCrc;
      if (!findPackFile(slot, active_.count, active_.packCrc, data.get(), location, &activeWordCrc, true)) {
        prefs.end();
        return false;
      }
    } else {
      findSlotFile(slot, count, packCrc, data.get(), location);
    }

    if (!serializeWordStates(engine.words, count, packCrc, data.get(), size)) {
      prefs.end();
      return false;
    }
    const uint32_t wordCrc = wp_storage_detail::wordDataCrc(data.get());
    char tempPath[16];
    slotPath(tempPath, slot, "tmp");
    if (!writeTemporary(tempPath, data.get(), size) || !readFile(tempPath, count, packCrc, data.get()) ||
        wp_storage_detail::wordDataCrc(data.get()) != wordCrc) {
      prefs.end();
      return false;
    }
    const uint32_t generation = active_.generation + (active_.generation == UINT32_MAX ? 3u : 1u);
    fillSnapshot(next_, engine, packCrc, wordCrc, generation);

    if (!writeBlob(prefs, snapshotKey(generation), next_) || !writeSchemaBlobs(prefs, next_) ||
        !publishTemporary(slot, location)) {
      prefs.end();
      return false;
    }
    if (prefs.getUChar("schema", 0) != SCHEMA && prefs.putUChar("schema", SCHEMA) != 1) {
      prefs.end();
      return false;
    }
    prefs.end();
    active_ = next_;
    saved(nowMs);
    return true;
  }

  // Read an inactive slot without replacing the active engine or its daily state.
  bool countSlotBoxes(uint8_t slot, uint16_t count, uint32_t packCrc, wp_growth::ShelfStats& stats) {
    if (count > WP_MAX_WORDS || slot >= TOTAL_PACK_SLOTS || !begin()) return false;
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[wordStateFileSize(count)]);
    SaveLocation location = NONE;
    if (!data || !findSlotFile(slot, count, packCrc, data.get(), location)) return false;
    const uint8_t* bytes = data.get() + wp_storage_detail::DATA_OFFSET;
    for (uint16_t i = 0; i < count; ++i, bytes += sizeof(WordState)) {
      stats.count(bytes[2] & 7, bytes[2] >> 3, bytes[3]);
    }
    return true;
  }

private:
  static constexpr uint8_t SCHEMA = 2;
  bool loadedExisting_ = false;
  enum SaveLocation { NONE, PRIMARY, BACKUP };

  static void slotPath(char (&out)[16], uint8_t slot, const char* ext) {
    std::snprintf(out, sizeof(out), "/state/p%u.%s", static_cast<unsigned>(slot), ext);
  }

  struct Snapshot {
    uint32_t generation = 0;
    uint32_t packCrc = 0;
    uint32_t wordCrc = 0;
    uint16_t count = 0;
    PetSaveV2 pet;
    DaySaveV2 day;
    StatSaveV2 stat;
    CfgSaveV2 cfg;
    uint8_t firstTodayBits[WordPetEngine::BITMAP_BYTES]{};
    uint8_t queuedForQuizBits[WordPetEngine::BITMAP_BYTES]{};
    uint8_t newStudiedToday = 0;
    uint8_t earlyCorrectCounter = 0;
  };

  bool mounted_ = false;
  bool factoryCheckDone_ = false;
  Snapshot active_{};
  Snapshot next_{};
  Snapshot slots_[2]{};

  static const char* snapshotKey(uint32_t generation) { return generation % 2 ? "state1" : "state0"; }

  static bool hasSaveKeys(Preferences& prefs) {
    return prefs.isKey("schema") || prefs.isKey("state0") || prefs.isKey("state1") ||
           prefs.isKey("pet") || prefs.isKey("day") || prefs.isKey("stat") || prefs.isKey("cfg") ||
           prefs.isKey("v3") || prefs.isKey("v35") || prefs.isKey("g35") || prefs.isKey("r37");
  }

  static bool namespaceMissing(const char* name) {
    nvs_handle_t handle;
    const esp_err_t result = nvs_open(name, NVS_READONLY, &handle);
    if (result == ESP_OK) nvs_close(handle);
    return result == ESP_ERR_NVS_NOT_FOUND;
  }

  static bool confirmFactoryBlank() {
    Preferences prefs;
    if (prefs.begin("wp2", true)) {
      const bool existing = hasSaveKeys(prefs);
      prefs.end();
      if (existing) return false;
    } else if (!namespaceMissing("wp2")) {
      return false;
    }
    if (prefs.begin("wordpet", true)) {
      const bool existing = prefs.isKey("lv");
      prefs.end();
      if (existing) return false;
    } else if (!namespaceMissing("wordpet")) {
      return false;
    }
    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
    if (!partition) return false;
    // An erased flash partition is the only case eligible for automatic provisioning.
    uint8_t block[256];
    for (size_t offset = 0; offset < partition->size; offset += sizeof(block)) {
      const size_t bytes = std::min<size_t>(sizeof(block), partition->size - offset);
      if (esp_partition_read(partition, offset, block, bytes) != ESP_OK ||
          std::any_of(block, block + bytes, [](uint8_t byte) { return byte != 0xFF; })) return false;
    }
    return true;
  }

  template<class T>
  static bool readBlob(Preferences& prefs, const char* key, T& value) {
    return prefs.isKey(key) && prefs.getBytesLength(key) == sizeof(T) &&
           prefs.getBytes(key, &value, sizeof(T)) == sizeof(T);
  }

  template<class T>
  static bool writeBlob(Preferences& prefs, const char* key, const T& value) {
    return prefs.putBytes(key, &value, sizeof(T)) == sizeof(T);
  }

  static bool writeSchemaBlobs(Preferences& prefs, const Snapshot& snapshot) {
    return writeBlob(prefs, "pet", snapshot.pet) && writeBlob(prefs, "day", snapshot.day) &&
           writeBlob(prefs, "stat", snapshot.stat) && writeBlob(prefs, "cfg", snapshot.cfg);
  }

  static bool readSchemaBlobs(Preferences& prefs, Snapshot& snapshot) {
    return readBlob(prefs, "pet", snapshot.pet) && readBlob(prefs, "day", snapshot.day) &&
           readBlob(prefs, "stat", snapshot.stat) && readBlob(prefs, "cfg", snapshot.cfg);
  }

  static void applySnapshot(WordPetEngine& engine, const Snapshot& snapshot) {
    engine.pet = snapshot.pet;
    engine.day = snapshot.day;
    engine.stat = snapshot.stat;
    engine.cfg = snapshot.cfg;
    std::memcpy(engine.firstTodayBits, snapshot.firstTodayBits, sizeof(snapshot.firstTodayBits));
    std::memcpy(engine.queuedForQuizBits, snapshot.queuedForQuizBits, sizeof(snapshot.queuedForQuizBits));
    engine.newStudiedToday = snapshot.newStudiedToday;
    engine.earlyCorrectCounter = snapshot.earlyCorrectCounter;
  }

  static void fillSnapshot(Snapshot& snapshot, const WordPetEngine& engine, uint32_t packCrc,
                           uint32_t wordCrc, uint32_t generation) {
    snapshot = {};
    snapshot.generation = generation;
    snapshot.packCrc = packCrc;
    snapshot.wordCrc = wordCrc;
    snapshot.count = engine.vocabCount;
    snapshot.pet = engine.pet;
    snapshot.day = engine.day;
    snapshot.stat = engine.stat;
    snapshot.cfg = engine.cfg;
    std::memcpy(snapshot.firstTodayBits, engine.firstTodayBits, sizeof(snapshot.firstTodayBits));
    std::memcpy(snapshot.queuedForQuizBits, engine.queuedForQuizBits, sizeof(snapshot.queuedForQuizBits));
    snapshot.newStudiedToday = engine.newStudiedToday;
    snapshot.earlyCorrectCounter = engine.earlyCorrectCounter;
  }

  static bool readFile(const char* path, uint16_t count, uint32_t packCrc, uint8_t* data,
                       const uint32_t* requiredWordCrc = nullptr) {
    File file = LittleFS.open(path, "r");
    if (!file) return false;
    const std::size_t size = wordStateFileSize(count);
    const bool ok = file.size() == size && file.read(data, size) == size &&
                    validateWordStateFile(data, size, count, packCrc, requiredWordCrc);
    file.close();
    return ok;
  }

  bool readSnapshots(Preferences& prefs) {
    for (unsigned i = 0; i < 2; ++i) {
      if (!readBlob(prefs, snapshotKey(i), slots_[i]) || slots_[i].cfg.activePack >= TOTAL_PACK_SLOTS ||
          slots_[i].count > WP_MAX_WORDS) slots_[i] = {};
    }
    return slots_[0].generation || slots_[1].generation;
  }

  static bool slotHasFiles(uint8_t slot) {
    char path[16];
    for (const char* ext : {"bin", "bak", "tmp"}) {
      slotPath(path, slot, ext);
      if (LittleFS.exists(path)) return true;
    }
    return false;
  }

  static bool findPackFile(uint8_t slot, uint16_t count, uint32_t packCrc, uint8_t* data,
                           SaveLocation& location, const uint32_t* requiredWordCrc = nullptr,
                           bool forPublish = false) {
    if (findSlotFile(slot, count, packCrc, data, location, requiredWordCrc)) return true;
    // Older firmware used slot 0 even for custom books. Keep that file untouched on publish.
    if (!slot || !wp_storage_detail::legacyShelfSlot(slot) ||
        !findSlotFile(0, count, packCrc, data, location, requiredWordCrc)) return false;
    if (forPublish) location = NONE;
    return true;
  }

  static bool findSlotFile(uint8_t slot, uint16_t count, uint32_t packCrc, uint8_t* data,
                           SaveLocation& location, const uint32_t* requiredWordCrc = nullptr) {
    char path[16];
    slotPath(path, slot, "bin");
    if (readFile(path, count, packCrc, data, requiredWordCrc)) {
      location = PRIMARY;
      return true;
    }
    slotPath(path, slot, "bak");
    if (readFile(path, count, packCrc, data, requiredWordCrc)) {
      location = BACKUP;
      return true;
    }
    location = NONE;
    return false;
  }

  static bool writeTemporary(const char* tempPath, const uint8_t* data, std::size_t size) {
    File file = LittleFS.open(tempPath, "w");
    if (!file) return false;
    const std::size_t written = file.write(data, size);
    file.flush();
    const bool ok = written == size && file.getWriteError() == 0;
    file.close();
    return ok;
  }

  static bool publishTemporary(uint8_t slot, SaveLocation location) {
    char primaryPath[16], backupPath[16], tempPath[16];
    slotPath(primaryPath, slot, "bin");
    slotPath(backupPath, slot, "bak");
    slotPath(tempPath, slot, "tmp");
    if (location == PRIMARY) {
      if (LittleFS.exists(backupPath) && !LittleFS.remove(backupPath)) return false;
      if (!LittleFS.rename(primaryPath, backupPath)) return false;
    } else if (LittleFS.exists(primaryPath) && !LittleFS.remove(primaryPath)) {
      // Preserve the backup if it was the last valid save.
      return false;
    }
    return LittleFS.rename(tempPath, primaryPath);
  }

  static LoadStatus loadLegacy(WordPetEngine& engine, uint16_t count) {
    Preferences prefs;
    if (!prefs.begin("wordpet", true)) return namespaceMissing("wordpet") ? LOAD_FRESH : LOAD_CORRUPT;
    if (!prefs.isKey("lv")) {
      prefs.end();
      return LOAD_FRESH;
    }
    std::unique_ptr<uint8_t[]> mastery(new (std::nothrow) uint8_t[WP_MAX_WORDS]());
    std::unique_ptr<uint8_t[]> wrongs(new (std::nothrow) uint8_t[WP_MAX_WORDS]());
    if (!mastery || !wrongs) {
      prefs.end();
      return LOAD_OOM;
    }
    if (!readLegacyArray(prefs, "mast", mastery.get()) || !readLegacyArray(prefs, "wrg", wrongs.get())) {
      prefs.end();
      return LOAD_CORRUPT;
    }
    engine.migrateFromV1(count, mastery.get(), wrongs.get(), prefs.getUChar("lv", 1),
                         prefs.getUShort("exp", 0), prefs.getUChar("hun", 80),
                         prefs.getUChar("moo", 85), prefs.getUShort("coin", 5),
                         prefs.getUShort("ok", 0), prefs.getUShort("cmb", 0), prefs.getUChar("snd", 1));
    prefs.end();
    return LOAD_OK;
  }

  static bool readLegacyArray(Preferences& prefs, const char* key, uint8_t* data) {
    if (!prefs.isKey(key)) return true;
    const std::size_t size = prefs.getBytesLength(key);
    return size && size <= WP_MAX_WORDS && prefs.getBytes(key, data, size) == size;
  }
};
#endif  // ARDUINO
