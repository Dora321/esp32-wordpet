#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

class File {
public:
  File() = default;
  explicit File(std::vector<uint8_t>* file) : file_(file) {}
  explicit operator bool() const { return file_ != nullptr; }
  bool isDirectory() const { return false; }
  size_t size() const { return file_ ? file_->size() : 0; }
  bool seek(size_t offset) {
    if (!file_ || offset > size()) return false;
    position_ = offset;
    return true;
  }
  size_t read(uint8_t* data, size_t bytes) {
    if (!file_) return 0;
    bytes = std::min(bytes, size() - position_);
    if (bytes) std::memcpy(data, file_->data() + position_, bytes);
    position_ += bytes;
    return bytes;
  }
  size_t write(const uint8_t* data, size_t bytes) {
    if (!file_) return 0;
    if (position_ + bytes > size()) file_->resize(position_ + bytes);
    if (bytes) std::memcpy(file_->data() + position_, data, bytes);
    position_ += bytes;
    return bytes;
  }
  void close() { file_ = nullptr; }
  void flush() {}
  int getWriteError() const { return 0; }

private:
  std::vector<uint8_t>* file_ = nullptr;
  size_t position_ = 0;
};

inline struct {
  std::map<std::string, std::vector<uint8_t>> files;
  std::set<std::string> directories;
  bool begin(bool, const char*, int, const char*) { return true; }
  bool format() { files.clear(); directories.clear(); return true; }
  bool exists(const char* path) const { return files.count(path) || directories.count(path); }
  bool mkdir(const char* path) { return directories.insert(path).second; }
  bool remove(const char* path) { return files.erase(path) != 0; }
  bool rename(const char* from, const char* to) {
    auto source = files.extract(from);
    if (source.empty()) return false;
    files.erase(to);
    source.key() = to;
    return files.insert(std::move(source)).inserted;
  }
  File open(const char* path, const char* mode) {
    if (*mode == 'w') {
      auto& file = files[path];
      file.clear();
      return File(&file);
    }
    const auto entry = files.find(path);
    return entry == files.end() ? File() : File(&entry->second);
  }
} LittleFS;
