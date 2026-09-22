#pragma once

#include "ros2sa/model.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ros2sa {

struct NodeFact { std::string key, name, type; SourceLocation location; };
struct CallbackFact {
  std::string key, kind;
  std::optional<std::string> function_key, node_key, callback_group_key;
  SourceLocation location;
};
struct CallbackGroupFact { std::string key, type; std::optional<std::string> node_key; bool implicit; SourceLocation location; };
struct ExecutorFact { std::string key, type; SourceLocation location; };
struct SpinFact { std::string key, kind; std::optional<std::string> executor_key, node_key; SourceLocation location; };
struct RelationFact { std::string owner_key, target_key; };

struct ProjectFacts {
  std::vector<NodeFact> nodes;
  std::vector<CallbackFact> callbacks;
  std::vector<CallbackGroupFact> callbackgroups;
  std::vector<ExecutorFact> executors;
  std::vector<RelationFact> executor_nodes;
  std::vector<RelationFact> executor_callbackgroups;
  std::vector<SpinFact> spins;
};

class ProjectAggregator {
 public:
  explicit ProjectAggregator(std::filesystem::path project_root);
  ProjectModel aggregate(const ProjectFacts& facts) const;

 private:
  SourceLocation normalize(SourceLocation location) const;
  std::filesystem::path project_root_;
};

}  // namespace ros2sa
