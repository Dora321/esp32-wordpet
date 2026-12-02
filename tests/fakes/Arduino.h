#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <type_traits>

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
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    print(buffer);
  }
};

inline struct {
  int available() const { return 0; }
  int read() const { return -1; }
} Serial;
