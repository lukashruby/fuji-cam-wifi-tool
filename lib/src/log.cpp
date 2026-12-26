#include "log.hpp"

#include <stdarg.h>
#include <stdlib.h>
#include <algorithm>
#include <string.h>
#include <errno.h>
#include <memory>
#include <chrono>
#include <ctime>

namespace fcwt {

void log(uint8_t level, std::string msg) {
  if (level <= log_conf.level) {
    auto const now = std::chrono::system_clock::now();
    std::time_t const t = std::chrono::system_clock::to_time_t(now);
    int const ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count() % 1000);
    char stamp[16] = {};
    std::strftime(stamp, sizeof(stamp), "%H:%M:%S", std::localtime(&t));
    printf("%s.%03d ", stamp, ms);
    switch(level) {
      case LOG_ERROR: {
        printf("[ERROR] %s\n", msg.c_str());
        break;
      }
      case LOG_WARN: {
        printf("[WARN] %s\n", msg.c_str());
        break;
      }
      case LOG_INFO: {
        printf("[INFO] %s\n", msg.c_str());
        break;
      }
      case LOG_DEBUG: {
        printf("[DEBUG] %s\n", msg.c_str());
        break;
      }
      case LOG_DEBUG2: {
        printf("[DEBUG2] %s\n", msg.c_str());
        break;
      }
    }
    fflush(stdout);
  }
}

std::string hex_format(void const* data, size_t const sizeBytes) {
  std::string output = "[";
  size_t i = 0;

  while (i < sizeBytes) {
    output.append(string_format("%02X", static_cast<unsigned char const*>(data)[i]));
    ++i;
    if (i == sizeBytes) break;

    if (i % 4 == 0)
      output.append(" ");
    else
      output.append(":");
  }

  output.append("]");

  return output;
}

void print_ascii(void const* data, size_t const sizeBytes, append_newline anl) {
  for (size_t i = 0; i < sizeBytes; ++i) {
    char c = static_cast<char const*>(data)[i];
    if (c < ' ' || c > '~') c = '.';
    printf("%c", c);
  }

  if (anl == newline) printf("\n");
}

void print_uint32(void const* data, size_t sizeBytes, append_newline anl) {
  auto bytes = static_cast<uint8_t const*>(data);
  size_t const numInts = sizeBytes / 4;
  for (size_t i = 0; i < numInts; ++i) {
    uint32_t u;
    memcpy(&u, &bytes[i * 4], 4);
    if (i > 0)
      printf("%u\n", u);
    else
      printf("%u\n", u);
  }

  // remaining bytes
  auto const remainingBytes = sizeBytes % 4;
  if (remainingBytes > 0) printf(" ");
  printf("%s", hex_format(&bytes[numInts * 4], remainingBytes).c_str());
}

void fatal_error(char const* msg) {
  int const err = errno;
  log(LOG_ERROR, string_format("%s (errno %d: %s)", msg, err, strerror(err)));
  abort();
}

std::string string_format(char const* format, ...) {
  va_list args;
  va_start(args, format);
  int const length = std::vsnprintf(nullptr, 0, format, args);
  va_end(args);
  std::string result;
  if (length > 0)
  {
    size_t size = length + 1;
    std::unique_ptr<char[]> buf(new char[size]);
    va_start(args, format);
    if (std::vsnprintf(buf.get(), size, format, args) == length)
      result.assign(buf.get(), buf.get() + size - 1);
    va_end(args);
  }
  
  return result;
}

}  // namespace fcwt
