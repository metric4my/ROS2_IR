#pragma once

#include "ros2sa/model.hpp"

#include <string>
#include <vector>

namespace ros2sa {

struct LockRecord {
  std::string id;
  std::string name;
  std::string mode;
  std::string resolution;
};

struct ObjectRecord {
  std::string id;
  std::string name;
  std::string resolution;
};

struct AccessObservation {
  std::string context_id;
  std::vector<std::string> may_lockset;
  std::vector<std::string> must_lockset;
  std::string precision;
};

struct MemoryAccessRecord {
  std::string id;
  ObjectRecord object;
  std::string kind;
  SourceLocation location;
  std::vector<AccessObservation> observations;
};

struct FunctionRecord {
  std::string id;
  std::string name;
  SourceLocation location;
  std::vector<MemoryAccessRecord> memory_accesses;
};

struct CallbackBinding {
  std::string callback_id;
  std::string function_id;
};

struct LocksetSidecar {
  std::vector<FunctionRecord> functions;
  std::vector<LockRecord> locks;
  std::vector<CallbackBinding> callback_bindings;
};

}  // namespace ros2sa
