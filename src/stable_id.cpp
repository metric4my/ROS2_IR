#include "ros2sa/stable_id.hpp"

#include <iomanip>
#include <sstream>

namespace ros2sa {
namespace {

void hash_bytes(std::uint64_t& hash, std::string_view value) {
  constexpr std::uint64_t prime = 1099511628211ULL;
  for (const unsigned char byte : value) {
    hash ^= byte;
    hash *= prime;
  }
  hash ^= 0xffU;
  hash *= prime;
}

}  // namespace

std::string stable_id(std::string_view kind, std::string_view stable_key,
                      const SourceLocation& location) {
  std::uint64_t hash = 14695981039346656037ULL;
  hash_bytes(hash, kind);
  hash_bytes(hash, stable_key);
  hash_bytes(hash, location.file);
  hash_bytes(hash, std::to_string(location.line));
  hash_bytes(hash, std::to_string(location.column));
  std::ostringstream output;
  output << kind << '-' << std::hex << std::setfill('0') << std::setw(16) << hash;
  return output.str();
}

}  // namespace ros2sa
