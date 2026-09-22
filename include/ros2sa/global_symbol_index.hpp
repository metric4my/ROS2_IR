#pragma once

#include "ros2sa/model.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ros2sa {

struct SymbolRecord {
  std::string usr;
  std::string qualified_name;
  std::string canonical_type;
  SourceLocation declaration;
  std::optional<SourceLocation> definition;
};

class GlobalSymbolIndex {
 public:
  void observe(SymbolRecord record);
  const SymbolRecord* find(const std::string& usr) const;
  std::vector<SymbolRecord> symbols() const;
  std::size_t size() const noexcept { return records_.size(); }

 private:
  std::map<std::string, SymbolRecord> records_;
};

}  // namespace ros2sa
