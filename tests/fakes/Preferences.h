#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

class Preferences {
public:
  using Blobs = std::map<std::string, std::vector<uint8_t>>;
  static inline std::map<std::string, Blobs> namespaces;

  bool begin(const char* name, bool readOnly) {
    if (readOnly && !namespaces.count(name)) return false;
    blobs_ = &namespaces[name];
    return true;
  }
  void end() { blobs_ = nullptr; }
  bool isKey(const char* key) const { return blobs_->count(key) != 0; }
  size_t getBytesLength(const char* key) const { return isKey(key) ? blobs_->at(key).size() : 0; }
  size_t getBytes(const char* key, void* out, size_t bytes) const {
    const size_t length = getBytesLength(key);
    if (!length || length > bytes) return 0;
    std::memcpy(out, blobs_->at(key).data(), length);
    return length;
  }
  size_t putBytes(const char* key, const void* data, size_t bytes) {
    const auto* begin = static_cast<const uint8_t*>(data);
    (*blobs_)[key].assign(begin, begin + bytes);
    return bytes;
  }
  uint8_t getUChar(const char* key, uint8_t fallback) const {
    uint8_t value = 0;
    return getBytes(key, &value, sizeof(value)) == sizeof(value) ? value : fallback;
  }
  uint16_t getUShort(const char* key, uint16_t fallback) const {
    uint16_t value = 0;
    return getBytes(key, &value, sizeof(value)) == sizeof(value) ? value : fallback;
  }
  size_t putUChar(const char* key, uint8_t value) { return putBytes(key, &value, sizeof(value)); }

private:
  Blobs* blobs_ = nullptr;
};
