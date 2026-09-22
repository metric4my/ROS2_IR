#include "ros2sa/global_symbol_index.hpp"

#include <stdexcept>

namespace ros2sa {

void GlobalSymbolIndex::observe(SymbolRecord record) {
  if (record.usr.empty()) throw std::invalid_argument("symbol USR must not be empty");
  const auto found = records_.find(record.usr);
  if (found == records_.end()) {
    records_.emplace(record.usr, std::move(record));
    return;
  }
  auto& current = found->second;
  if (current.qualified_name.empty()) current.qualified_name = std::move(record.qualified_name);
  if (current.canonical_type.empty()) current.canonical_type = std::move(record.canonical_type);
  if (record.definition) current.definition = std::move(record.definition);
}

const SymbolRecord* GlobalSymbolIndex::find(const std::string& usr) const {
  const auto found = records_.find(usr);
  return found == records_.end() ? nullptr : &found->second;
}

std::vector<SymbolRecord> GlobalSymbolIndex::symbols() const {
  std::vector<SymbolRecord> result;
  result.reserve(records_.size());
  for (const auto& item : records_) result.push_back(item.second);
  return result;
}

}  // namespace ros2sa
