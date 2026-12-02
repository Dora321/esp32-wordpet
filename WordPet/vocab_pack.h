#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <cstdio>

#ifdef ARDUINO
#include <LittleFS.h>
#include <esp_heap_caps.h>
#endif

#include "vocab_data.h"
#include "ipa_font5x7.h"
#include "vocab_ipa.h"

static constexpr uint8_t MAX_CUSTOM_PACKS = 10;
static constexpr uint8_t TOTAL_PACK_SLOTS = MAX_CUSTOM_PACKS + 1;

struct VocabView {
  char en[20];
  uint8_t posId;
  char pos[8];
  char cnShort[24];
  char cnFull[36];
  uint16_t distractors[3];
  uint8_t blankPos;
  char blankWrong[3];
  char ipa[wp_ipa::MAX_BYTES + 1] = "";
};

namespace wp_vocab_detail {

// WPK1's fixed header and record fields are serialized in little-endian order.
constexpr size_t HEADER_SIZE = 36;
constexpr size_t NAME_SIZE = 24;
constexpr uint16_t WPK_FLAG_IPA = 1;
constexpr size_t IPA_FOOTER_SIZE = 12;
constexpr size_t PREFIX_SIZE = 11;
constexpr size_t MIN_RECORD_SIZE = PREFIX_SIZE + 5;  // One English byte and four terminators.
constexpr size_t MAX_RECORD_SIZE = PREFIX_SIZE + sizeof(VocabView::en) + sizeof(VocabView::pos) +
    sizeof(VocabView::cnShort) + sizeof(VocabView::cnFull);

struct PackHeader {
  uint16_t count;
  char name[NAME_SIZE + 1];
  uint32_t crc;
  size_t baseSize;
  size_t ipaSize;
  uint32_t ipaCrc;
};

inline bool customId(uint8_t id) {
  return id >= 1 && id <= MAX_CUSTOM_PACKS;
}

inline void packPath(char (&path)[16], uint8_t id, const char* extension) {
  std::snprintf(path, sizeof(path), "/packs/p%u.%s", static_cast<unsigned>(id), extension);
}

inline uint16_t le16(const uint8_t* bytes) {
  return static_cast<uint16_t>(bytes[0] | (static_cast<uint16_t>(bytes[1]) << 8));
}

inline uint32_t le32(const uint8_t* bytes) {
  return le16(bytes) | (static_cast<uint32_t>(le16(bytes + 2)) << 16);
}

inline uint32_t updateCrc(uint32_t crc, const uint8_t* data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0);
    }
  }
  return crc;
}

inline uint32_t stringCrc(const char* str) {
  return ~updateCrc(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(str), strlen(str));
}

inline bool validUtf8(const uint8_t* bytes, size_t size) {
  for (size_t i = 0; i < size;) {
    const uint8_t first = bytes[i++];
    if (first < 0x80) continue;
    if (first < 0xC2 || first > 0xF4) return false;

    const size_t tail = first < 0xE0 ? 1 : first < 0xF0 ? 2 : 3;
    if (tail > size - i) return false;
    const uint8_t second = bytes[i];
    if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second >= 0xA0) ||
        (first == 0xF0 && second < 0x90) || (first == 0xF4 && second >= 0x90)) return false;
    for (size_t j = 0; j < tail; ++j) {
      if ((bytes[i++] & 0xC0) != 0x80) return false;
    }
  }
  return true;
}

template <size_t Capacity>
inline bool readString(const uint8_t*& cursor, const uint8_t* end, char (&out)[Capacity]) {
  const auto* next = static_cast<const uint8_t*>(memchr(cursor, 0, end - cursor));
  if (!next) return false;
  const size_t length = next - cursor;
  if (length >= Capacity || !validUtf8(cursor, length)) return false;
  memcpy(out, cursor, length + 1);
  cursor = next + 1;
  return true;
}

template <size_t Capacity>
inline void copyBuiltInString(char (&out)[Capacity], const char* str) {
  const size_t length = strlen(str);
  const size_t copied = length < Capacity ? length : Capacity - 1;
  memcpy(out, str, copied);
  out[copied] = '\0';
}

struct BufferReader {
  const uint8_t* data;
  size_t size;

  bool operator()(size_t offset, uint8_t* out, size_t length) const {
    if (offset > size || length > size - offset) return false;
    memcpy(out, data + offset, length);
    return true;
  }
};

#ifdef ARDUINO
struct FileReader {
  File& file;

  bool operator()(size_t offset, uint8_t* out, size_t length) const {
    return file.seek(offset) && file.read(out, length) == length;
  }
};
#endif

template <typename Reader>
bool readIpa(const Reader& read, const PackHeader& header, uint16_t index, char (&out)[28]) {
  out[0] = '\0';
  if (!header.ipaSize) return true;
  const size_t table = header.baseSize + 4;
  const size_t strings = table + 2u * (header.count + 1u);
  uint8_t offsets[4];
  if (!read(table + 2u * index, offsets, sizeof(offsets))) return false;
  const size_t start = le16(offsets), end = le16(offsets + 2);
  if (start > end || end > header.ipaSize || (index == 0 && start != 0) ||
      (index + 1 == header.count && end != header.ipaSize) || end - start > wp_ipa::MAX_BYTES)
    return false;
  const size_t length = end - start;
  if (length && !read(strings + start, reinterpret_cast<uint8_t*>(out), length)) return false;
  out[length] = '\0';
  return wp_ipa::valid(out, length);
}

template <typename Reader>
bool readWord(const Reader& read, const PackHeader& header, uint16_t index, VocabView& out) {
  const size_t recordsStart = HEADER_SIZE + 4u * header.count;
  const size_t recordsSize = header.baseSize - recordsStart;
  const bool isLast = index + 1 == header.count;
  uint8_t offsets[8];
  if (!read(HEADER_SIZE + 4u * index, offsets, isLast ? 4 : 8)) return false;
  const size_t start = le32(offsets);
  const size_t end = isLast ? recordsSize : le32(offsets + 4);
  if ((index == 0 && start != 0) || start >= end || end > recordsSize) return false;
  const size_t length = end - start;
  if (length < MIN_RECORD_SIZE || length > MAX_RECORD_SIZE) return false;

  uint8_t record[MAX_RECORD_SIZE];
  if (!read(recordsStart + start, record, length) || record[0] > POS_OTHER) return false;
  out.posId = record[0];
  out.blankPos = record[1];
  for (int i = 0; i < 3; ++i) {
    const uint8_t letter = record[2 + i];
    if (letter < 'a' || letter > 'z') return false;
    out.blankWrong[i] = static_cast<char>(letter);
    out.distractors[i] = le16(record + 5 + 2 * i);
  }

  const uint8_t* cursor = record + PREFIX_SIZE;
  const uint8_t* limit = record + length;
  return readString(cursor, limit, out.en) && out.blankPos < strlen(out.en) &&
      readString(cursor, limit, out.pos) && readString(cursor, limit, out.cnShort) &&
      readString(cursor, limit, out.cnFull) && cursor == limit && readIpa(read, header, index, out.ipa);
}

template <typename Reader>
bool readHeader(const Reader& read, size_t size, PackHeader& header) {
  uint8_t bytes[HEADER_SIZE];
  if (size < HEADER_SIZE || !read(0, bytes, sizeof(bytes)) ||
      memcmp(bytes, "WPK1", 4) != 0) return false;
  header.count = le16(bytes + 4);
  if (header.count < 4 || header.count > 1000) return false;
  const uint16_t flags = le16(bytes + 34);
  if (flags > WPK_FLAG_IPA) return false;
  header.baseSize = size;
  header.ipaSize = 0;
  header.ipaCrc = 0;
  if (flags) {
    const size_t metadataSize = 4 + 2u * (header.count + 1u);
    uint8_t footer[IPA_FOOTER_SIZE], magic[4];
    if (size < HEADER_SIZE + metadataSize + IPA_FOOTER_SIZE ||
        !read(size - IPA_FOOTER_SIZE, footer, sizeof(footer)) ||
        memcmp(footer + 8, "IPA1", 4) != 0) return false;
    header.baseSize = le32(footer);
    if (header.baseSize < HEADER_SIZE ||
        header.baseSize > size - IPA_FOOTER_SIZE - metadataSize ||
        !read(header.baseSize, magic, sizeof(magic)) || memcmp(magic, "IPA1", 4) != 0) return false;
    header.ipaSize = size - IPA_FOOTER_SIZE - metadataSize - header.baseSize;
    if (header.ipaSize > 0xFFFF || !header.ipaSize) return false;
    header.ipaCrc = le32(footer + 4);
  }
  const size_t payloadSize = header.baseSize - HEADER_SIZE;
  if (payloadSize < header.count * (4 + MIN_RECORD_SIZE) ||
      payloadSize > header.count * (4 + MAX_RECORD_SIZE)) return false;

  const uint8_t* name = bytes + 6;
  if (!readString(name, name + NAME_SIZE, header.name)) return false;
  header.crc = le32(bytes + 30);
  return true;
}

template <typename Reader>
bool checkCrc(const Reader& read, size_t start, size_t end, uint32_t expected) {
  uint32_t crc = 0xFFFFFFFFu;
  uint8_t block[256];
  for (size_t offset = start; offset < end;) {
    const size_t length = end - offset < sizeof(block) ? end - offset : sizeof(block);
    if (!read(offset, block, length)) return false;
    crc = updateCrc(crc, block, length);
    offset += length;
  }
  return ~crc == expected;
}

template <typename Reader>
bool validatePack(const Reader& read, size_t size, PackHeader& header) {
  if (!readHeader(read, size, header) || !checkCrc(read, HEADER_SIZE, header.baseSize, header.crc) ||
      (header.ipaSize && !checkCrc(read, header.baseSize, size - IPA_FOOTER_SIZE, header.ipaCrc)))
    return false;

  VocabView word{};
  for (uint16_t i = 0; i < header.count; ++i) {
    if (!readWord(read, header, i, word)) return false;
  }
  return true;
}

inline bool containsDistractor(const uint16_t (&options)[3], uint16_t index) {
  return options[0] == index || options[1] == index || options[2] == index;
}

inline void fillDistractors(VocabView& word, uint16_t index, uint16_t count) {
  // Reserve valid choices before filling gaps, including choices in later slots.
  for (int i = 0; i < 3; ++i) {
    uint16_t& id = word.distractors[i];
    if (id >= count || id == index || (i > 0 && id == word.distractors[0]) ||
        (i > 1 && id == word.distractors[1])) id = 0xFFFF;
  }
  uint16_t candidate = (index + 1u) % count;
  for (uint16_t& id : word.distractors) {
    if (id != 0xFFFF) continue;
    while (candidate == index || containsDistractor(word.distractors, candidate)) {
      candidate = (candidate + 1u) % count;
    }
    id = candidate;
  }
}

}  // namespace wp_vocab_detail

class VocabPackManager {
public:
  bool activeCustom = false;
  uint8_t activePackId = 0;
  char packName[25] = "内置600词";
  uint16_t wordCount = VOCAB_COUNT;
  uint32_t packCrc = 0;

  VocabPackManager() = default;
  VocabPackManager(const VocabPackManager&) = delete;
  VocabPackManager& operator=(const VocabPackManager&) = delete;

  ~VocabPackManager() { closeCustomSource(); }

  void useBuiltIn() {
    closeCustomSource();
    buffer_ = nullptr;
    size_ = 0;
    activeCustom = false;
    activePackId = 0;
    strcpy(packName, "内置600词");
    wordCount = VOCAB_COUNT;

    // Match the built-in pack identity used by the existing word-state saves.
    packCrc = 0x12345678u;
    for (const VocabWord& word : VOCAB_LIST) {
      packCrc ^= wp_vocab_detail::stringCrc(word.en);
      packCrc = (packCrc << 5) | (packCrc >> 27);
      packCrc ^= wp_vocab_detail::stringCrc(word.cnShort) ^ word.posId;
    }
  }

  // The caller keeps the buffer alive and immutable while this pack is active.
  bool loadFromBuffer(const uint8_t* buf, size_t len, uint8_t packId) {
    wp_vocab_detail::PackHeader header{};
    if (!buf || !wp_vocab_detail::customId(packId) ||
        !wp_vocab_detail::validatePack(wp_vocab_detail::BufferReader{buf, len}, len, header)) {
      return false;
    }
#ifdef ARDUINO
    if (buf == ownedBuf_) return false;
#endif
    closeCustomSource();
    buffer_ = buf;
    activate(header, len, packId);
    return true;
  }

#ifdef ARDUINO
  bool loadFromLittleFS(uint8_t packId) {
    if (!wp_vocab_detail::customId(packId) || !mountLittleFS()) return false;
    File candidate = openPack(packId);
    if (!candidate || candidate.isDirectory()) return false;
    const size_t len = candidate.size();
    auto* cache = readRamCache(candidate, len);
    wp_vocab_detail::PackHeader header{};
    const bool valid = cache
        ? wp_vocab_detail::validatePack(wp_vocab_detail::BufferReader{cache, len}, len, header)
        : wp_vocab_detail::validatePack(wp_vocab_detail::FileReader{candidate}, len, header);
    if (!valid) {
      free(cache);
      return false;
    }
    closeCustomSource();
    if (cache) {
      ownedBuf_ = cache;
      buffer_ = cache;
    } else {
      file_ = candidate;
    }
    activate(header, len, packId);
    return true;
  }

  bool releaseRamCacheForRadio() {
    if (ownedBuf_) {
      File candidate = openPack(activePackId);
      wp_vocab_detail::PackHeader header{};
      if (!candidate || candidate.size() != size_ ||
          !wp_vocab_detail::readHeader(wp_vocab_detail::FileReader{candidate}, size_, header) ||
          header.crc != packCrc || header.count != wordCount || header.baseSize != header_.baseSize ||
          header.ipaCrc != header_.ipaCrc) return false;
      closeCustomSource();
      file_ = candidate;
    }
    radioActive_ = true;
    return true;
  }

  void reloadRamCacheAfterRadio() {
    radioActive_ = false;
    if (!file_) return;
    auto* cache = readRamCache(file_, size_);
    if (!cache) return;
    using namespace wp_vocab_detail;
    const BufferReader read{cache, size_};
    PackHeader header{};
    if (!readHeader(read, size_, header) || header.crc != packCrc || header.count != wordCount ||
        header.baseSize != header_.baseSize || header.ipaCrc != header_.ipaCrc ||
        !checkCrc(read, HEADER_SIZE, header.baseSize, packCrc) ||
        (header.ipaSize && !checkCrc(read, header.baseSize, size_ - IPA_FOOTER_SIZE, header.ipaCrc))) {
      free(cache);
      return;
    }
    file_.close();
    ownedBuf_ = cache;
    buffer_ = cache;
  }

  bool hasCustomPack(uint8_t packId) {
    if (!wp_vocab_detail::customId(packId) || !mountLittleFS()) return false;
    char path[16];
    wp_vocab_detail::packPath(path, packId, "wpk");
    return LittleFS.exists(path);
  }

  bool customPackHeader(uint8_t packId, wp_vocab_detail::PackHeader& header) {
    if (!wp_vocab_detail::customId(packId) || !mountLittleFS()) return false;
    File file = openPack(packId);
    return file && !file.isDirectory() &&
           wp_vocab_detail::readHeader(wp_vocab_detail::FileReader{file}, file.size(), header);
  }

  bool deleteCustomPack(uint8_t packId) {
    if (!wp_vocab_detail::customId(packId) || !mountLittleFS()) return false;
    char path[16];
    wp_vocab_detail::packPath(path, packId, "wpk");
    if (!LittleFS.remove(path)) return false;
    if (activePackId == packId && (!buffer_ || ownedBuf_)) useBuiltIn();
    return true;
  }
#endif

  bool getWord(uint16_t idx, VocabView& out) {
    if (idx >= wordCount) return false;
    VocabView word{};
    if (activeCustom) {
      if (!getCustomWord(idx, word)) return false;
      wp_vocab_detail::fillDistractors(word, idx, wordCount);
    } else {
      return getBuiltInWord(idx, out);
    }
    out = word;
    return true;
  }

  static bool getBuiltInWord(uint16_t idx, VocabView& word) {
    if (idx >= VOCAB_COUNT) return false;
    const VocabWord& source = VOCAB_LIST[idx];
    wp_vocab_detail::copyBuiltInString(word.en, source.en);
    word.posId = source.posId;
    wp_vocab_detail::copyBuiltInString(word.pos, VOCAB_POS_LABELS[source.posId]);
    wp_vocab_detail::copyBuiltInString(word.cnShort, source.cnShort);
    wp_vocab_detail::copyBuiltInString(word.cnFull, source.cnFull);
    const uint16_t start = BUILTIN_IPA_OFF[idx], end = BUILTIN_IPA_OFF[idx + 1];
    memcpy(word.ipa, BUILTIN_IPA_POOL + start, end - start);
    word.ipa[end - start] = '\0';
    memcpy(word.distractors, source.distractors, sizeof(word.distractors));
    word.blankPos = source.blankPos;
    memcpy(word.blankWrong, source.blankWrong, sizeof(word.blankWrong));
    return true;
  }

private:
  const uint8_t* buffer_ = nullptr;
  size_t size_ = 0;
  wp_vocab_detail::PackHeader header_{};
#ifdef ARDUINO
  File file_;
  uint8_t* ownedBuf_ = nullptr;
  bool mounted_ = false, radioActive_ = false;

  static File openPack(uint8_t packId) {
    char path[16];
    wp_vocab_detail::packPath(path, packId, "wpk");
    return LittleFS.open(path, "r");
  }

  uint8_t* readRamCache(File& file, size_t len) const {
    constexpr size_t reserve = 48 * 1024;
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    if (radioActive_ || largest < reserve || len > largest - reserve) return nullptr;
    auto* cache = static_cast<uint8_t*>(heap_caps_malloc(len, MALLOC_CAP_8BIT));
    if (cache && (!file.seek(0) || file.read(cache, len) != len)) {
      free(cache);
      cache = nullptr;
    }
    return cache;
  }

  bool mountLittleFS() {
    if (!mounted_) mounted_ = LittleFS.begin(false, "/littlefs", 10, "spiffs");
    return mounted_;
  }
#endif

  void closeCustomSource() {
    buffer_ = nullptr;
#ifdef ARDUINO
    if (file_) file_.close();
    free(ownedBuf_);
    ownedBuf_ = nullptr;
#endif
  }

  void activate(const wp_vocab_detail::PackHeader& header, size_t size, uint8_t id) {
    header_ = header;
    size_ = size;
    activeCustom = true;
    activePackId = id;
    memcpy(packName, header.name, sizeof(packName));
    wordCount = header.count;
    packCrc = header.crc;
  }

  bool getCustomWord(uint16_t idx, VocabView& out) {
    if (buffer_) {
      return wp_vocab_detail::readWord(wp_vocab_detail::BufferReader{buffer_, size_},
                                      header_, idx, out);
    }
#ifdef ARDUINO
    if (file_) {
      return wp_vocab_detail::readWord(wp_vocab_detail::FileReader{file_}, header_, idx, out);
    }
#endif
    return false;
  }
};

using VocabProvider = VocabPackManager;
