#pragma once

#include <cstring>

#ifdef ARDUINO
#include <Print.h>
#else
#include <string>
#endif

namespace wp_csv_detail {
template<class WriteChar>
inline void escapeField(const char* field, WriteChar write) {
  if (!field) return;
  const bool quoted = std::strpbrk(field, ",\"\n\r") != nullptr;
  if (quoted) write('"');
  for (; *field; ++field) {
    if (*field == '"') write('"');
    write(*field);
  }
  if (quoted) write('"');
}
}  // namespace wp_csv_detail

#ifdef ARDUINO
inline void writeCsvField(Print& out, const char* field) {
  wp_csv_detail::escapeField(field, [&out](char ch) { out.write(static_cast<uint8_t>(ch)); });
}
#else
inline std::string formatCsvField(const char* field) {
  std::string result;
  wp_csv_detail::escapeField(field, [&result](char ch) { result.push_back(ch); });
  return result;
}
#endif
