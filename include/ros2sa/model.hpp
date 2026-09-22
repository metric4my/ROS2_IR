#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ros2sa {

struct SourceLocation {
  std::string file;
  std::uint32_t line = 0;
  std::uint32_t column = 0;
};

struct Node {
  std::string id;
  std::string name;
  std::string type;
  SourceLocation location;
};

struct Callback {
  std::string id;
  std::string kind;
  std::optional<std::string> function;
  std::optional<std::string> node;
  std::optional<std::string> callbackgroup;
  SourceLocation location;
};

struct CallbackGroup {
  std::string id;
  std::string type;
  std::optional<std::string> node;
  bool implicit = false;
  SourceLocation location;
};

struct Executor {
  std::string id;
  std::string type;
  std::vector<std::string> nodes;
  std::vector<std::string> callbackgroups;
  SourceLocation location;
};

struct Spin {
  std::string id;
  std::string kind;
  std::optional<std::string> executor;
  std::optional<std::string> node;
  SourceLocation location;
};

struct ProjectModel {
  std::vector<Node> nodes;
  std::vector<Callback> callbacks;
  std::vector<CallbackGroup> callbackgroups;
  std::vector<Executor> executors;
  std::vector<Spin> spins;
};

}  // namespace ros2sa
