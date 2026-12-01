#pragma once

#include "wordpet_engine.h"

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
                                  uint16_t expectedCount, uint32_t expectedPackCrc) {
  using namespace wp_storage_detail;
  return data && expectedCount <= WP_MAX_WORDS && size == wordStateFileSize(expectedCount) &&
         std::memcmp(data, "WPS1", 4) == 0 && readLe16(data + 4) == expectedCount &&
         readLe32(data + 6) == expectedPackCrc &&
         readLe32(data + DATA_CRC_OFFSET) == wpCrc32(data + DATA_OFFSET, size - DATA_OFFSET);
}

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

#include <memory>
#include <new>

class StorageV2 : public WordPetSaveBatch {
public:
  bool begin() {
    if (!mounted_) mounted_ = LittleFS.begin(true, "/littlefs", 10, "spiffs");
    return mounted_ && (LittleFS.exists("/state") || LittleFS.mkdir("/state"));
  }

  bool load(WordPetEngine& engine, uint16_t count, uint32_t packCrc, uint32_t nowMs = 0) {
    if (count > WP_MAX_WORDS || !begin()) return false;
    Preferences prefs;
    const bool opened = prefs.begin("wp2", true);
    if (opened && prefs.getUChar("schema", 0) == SCHEMA) {
      SaveLocation location = NONE;
      active_ = {};
      const std::size_t size = wordStateFileSize(count);
      std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[size]);
      const bool ok = data && findSaved(prefs, count, packCrc, data.get(), active_, location);
      prefs.end();
      if (!ok) return false;
      engine.reset(count);
      applySnapshot(engine, active_);
      if (!deserializeWordStates(data.get(), size, count, packCrc, engine.words)) return false;
      saved(nowMs);
      return true;
    }
    if (opened) prefs.end();

    if (!loadLegacy(engine, count)) engine.reset(count);
    return flush(engine, packCrc, nowMs, true);
  }

  bool flush(const WordPetEngine& engine, uint32_t packCrc, uint32_t nowMs, bool force = false) {
    if (!shouldFlush(nowMs, force)) return true;
    const uint16_t count = engine.vocabCount;
    if (count > WP_MAX_WORDS || !begin()) return false;
    Preferences prefs;
    if (!prefs.begin("wp2", false)) return false;

    const std::size_t size = wordStateFileSize(count);
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[size]);
    if (!data) {
      prefs.end();
      return false;
    }
    active_ = {};
    SaveLocation location = NONE;
    const bool recovered = findSaved(prefs, count, packCrc, data.get(), active_, location);
    if (recovered && active_.generation == 0) {
      // Preserve the settings for saves made with only the documented NVS blobs.
      active_.generation = 1;
      if (!writeBlob(prefs, snapshotKey(1), active_)) {
        prefs.end();
        return false;
      }
    } else if (!recovered) {
      slots_[0] = {};
      slots_[1] = {};
      if (readBlob(prefs, snapshotKey(0), slots_[0])) active_ = slots_[0];
      if (readBlob(prefs, snapshotKey(1), slots_[1]) &&
          newer(slots_[1].generation, active_.generation)) active_ = slots_[1];
    }

    if (!serializeWordStates(engine.words, count, packCrc, data.get(), size)) {
      prefs.end();
      return false;
    }
    const uint32_t wordCrc = wordDataCrc(data.get());
    if (!writeTemporary(data.get(), size) || !readFile(TEMP_PATH, count, packCrc, data.get()) ||
        wordDataCrc(data.get()) != wordCrc) {
      prefs.end();
      return false;
    }
    const uint32_t generation = active_.generation + (active_.generation == UINT32_MAX ? 3u : 1u);
    fillSnapshot(next_, engine, packCrc, wordCrc, generation);

    // Stage the metadata in the alternate NVS slot. A snapshot becomes readable
    // only when a validated word-state file has its pack, count and payload CRC.
    if (!writeBlob(prefs, snapshotKey(generation), next_) || !writeSchemaBlobs(prefs, next_) ||
        !publishTemporary(location)) {
      prefs.end();
      return false;
    }
    if (prefs.getUChar("schema", 0) != SCHEMA && prefs.putUChar("schema", SCHEMA) != 1) {
      prefs.end();
      return false;
    }
    prefs.end();
    saved(nowMs);
    return true;
  }

private:
  static constexpr uint8_t SCHEMA = 2;
  static constexpr const char* PRIMARY_PATH = "/state/p0.bin";
  static constexpr const char* BACKUP_PATH = "/state/p0.bak";
  static constexpr const char* TEMP_PATH = "/state/p0.tmp";
  enum SaveLocation { NONE, PRIMARY, BACKUP };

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
  Snapshot active_{};
  Snapshot next_{};
  Snapshot slots_[2]{};

  static const char* snapshotKey(uint32_t generation) { return generation % 2 ? "state1" : "state0"; }

  static bool newer(uint32_t a, uint32_t b) {
    return a != 0 && (b == 0 || (a != b && a - b < 0x80000000u));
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

  static uint32_t wordDataCrc(const uint8_t* data) {
    return wp_storage_detail::readLe32(data + wp_storage_detail::DATA_CRC_OFFSET);
  }

  static bool readFile(const char* path, uint16_t count, uint32_t packCrc, uint8_t* data) {
    File file = LittleFS.open(path, "r");
    if (!file) return false;
    const std::size_t size = wordStateFileSize(count);
    const bool ok = file.size() == size && file.read(data, size) == size &&
                    validateWordStateFile(data, size, count, packCrc);
    file.close();
    return ok;
  }

  bool findSaved(Preferences& prefs, uint16_t count, uint32_t packCrc, uint8_t* data,
                 Snapshot& out, SaveLocation& location) {
    slots_[0] = {};
    slots_[1] = {};
    const bool hasSlot[] = {readBlob(prefs, snapshotKey(0), slots_[0]),
                            readBlob(prefs, snapshotKey(1), slots_[1])};
    for (SaveLocation candidate : {PRIMARY, BACKUP}) {
      if (!readFile(candidate == PRIMARY ? PRIMARY_PATH : BACKUP_PATH, count, packCrc, data)) continue;
      const uint32_t wordCrc = wordDataCrc(data);
      if (!hasSlot[0] && !hasSlot[1] && prefs.getUChar("schema", 0) == SCHEMA && readSchemaBlobs(prefs, out)) {
        out.count = count;
        out.packCrc = packCrc;
        out.wordCrc = wordCrc;
        location = candidate;
        return true;
      }
      for (unsigned i = 0; i < 2; ++i) {
        const Snapshot& snapshot = slots_[i];
        if (hasSlot[i] && snapshot.count == count && snapshot.packCrc == packCrc &&
            snapshot.wordCrc == wordCrc && newer(snapshot.generation, out.generation)) out = snapshot;
      }
      if (out.generation) {
        location = candidate;
        return true;
      }
    }
    return false;
  }

  static bool writeTemporary(const uint8_t* data, std::size_t size) {
    File file = LittleFS.open(TEMP_PATH, "w");
    if (!file) return false;
    const std::size_t written = file.write(data, size);
    file.flush();
    const bool ok = written == size && file.getWriteError() == 0;
    file.close();
    return ok;
  }

  static bool publishTemporary(SaveLocation location) {
    if (location == PRIMARY) {
      if (LittleFS.exists(BACKUP_PATH) && !LittleFS.remove(BACKUP_PATH)) return false;
      if (!LittleFS.rename(PRIMARY_PATH, BACKUP_PATH)) return false;
    } else if (LittleFS.exists(PRIMARY_PATH) && !LittleFS.remove(PRIMARY_PATH)) {
      // Preserve the backup if it was the last valid save.
      return false;
    }
    return LittleFS.rename(TEMP_PATH, PRIMARY_PATH);
  }

  static bool loadLegacy(WordPetEngine& engine, uint16_t count) {
    Preferences prefs;
    if (!prefs.begin("wordpet", true)) return false;
    if (!prefs.isKey("lv")) {
      prefs.end();
      return false;
    }
    std::unique_ptr<uint8_t[]> mastery(new (std::nothrow) uint8_t[WP_MAX_WORDS]());
    std::unique_ptr<uint8_t[]> wrongs(new (std::nothrow) uint8_t[WP_MAX_WORDS]());
    if (!mastery || !wrongs) {
      prefs.end();
      return false;
    }
    readLegacyArray(prefs, "mast", mastery.get());
    readLegacyArray(prefs, "wrg", wrongs.get());
    engine.migrateFromV1(count, mastery.get(), wrongs.get(), prefs.getUChar("lv", 1),
                         prefs.getUShort("exp", 0), prefs.getUChar("hun", 80),
                         prefs.getUChar("moo", 85), prefs.getUShort("coin", 5),
                         prefs.getUShort("ok", 0), prefs.getUShort("cmb", 0), prefs.getUChar("snd", 1));
    prefs.end();
    return true;
  }

  static void readLegacyArray(Preferences& prefs, const char* key, uint8_t* data) {
    if (!prefs.isKey(key)) return;
    const std::size_t size = prefs.getBytesLength(key);
    if (size && size <= WP_MAX_WORDS && prefs.getBytes(key, data, size) != size) {
      std::fill_n(data, WP_MAX_WORDS, 0);
    }
  }
};
#endif  // ARDUINO
