#include "ros2sa/project_aggregator.hpp"
#include "ros2sa/stable_id.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace ros2sa {
namespace {
template <typename Entity>
bool ordered(const Entity& left, const Entity& right) {
  if (left.location.file != right.location.file) return left.location.file < right.location.file;
  if (left.location.line != right.location.line) return left.location.line < right.location.line;
  return left.id < right.id;
}
template <typename T> void unique_sort(std::vector<T>& values) {
  std::sort(values.begin(), values.end());
  values.erase(std::unique(values.begin(), values.end()), values.end());
}
}  // namespace

ProjectAggregator::ProjectAggregator(std::filesystem::path project_root)
    : project_root_(std::filesystem::absolute(std::move(project_root)).lexically_normal()) {}

SourceLocation ProjectAggregator::normalize(SourceLocation location) const {
  std::filesystem::path path(location.file);
  if (path.is_absolute()) {
    const auto relative = path.lexically_normal().lexically_relative(project_root_);
    if (!relative.empty() && *relative.begin() != "..") path = relative;
  }
  location.file = path.generic_string();
  return location;
}

ProjectModel ProjectAggregator::aggregate(const ProjectFacts& facts) const {
  ProjectModel model;
  std::map<std::string, std::string> node_ids, group_ids, executor_ids;
  std::map<std::string, NodeFact> nodes;
  std::map<std::string, CallbackGroupFact> groups;
  std::map<std::string, ExecutorFact> executors;
  for (const auto& fact : facts.nodes) nodes.emplace(fact.key, fact);
  for (const auto& fact : facts.callbackgroups) groups.emplace(fact.key, fact);
  for (const auto& callback : facts.callbacks) {
    if (callback.node_key && !callback.callback_group_key) {
      const auto key = *callback.node_key + "#implicit-default-group";
      const auto node = nodes.find(*callback.node_key);
      const SourceLocation location = node == nodes.end() ? callback.location : node->second.location;
      groups.emplace(key, CallbackGroupFact{key, "MutuallyExclusive", callback.node_key, true, location});
    }
  }
  for (const auto& fact : facts.executors) executors.emplace(fact.key, fact);

  for (const auto& [key, fact] : nodes) {
    const auto location = normalize(fact.location);
    const auto id = stable_id("node", key, location);
    node_ids.emplace(key, id);
    model.nodes.push_back({id, fact.name, fact.type, location});
  }
  for (const auto& [key, fact] : groups) {
    const auto location = normalize(fact.location);
    const auto id = stable_id("callbackgroup", key, location);
    group_ids.emplace(key, id);
    std::optional<std::string> node;
    if (fact.node_key) { const auto found = node_ids.find(*fact.node_key); if (found != node_ids.end()) node = found->second; }
    model.callbackgroups.push_back({id, fact.type, node, fact.implicit, location});
  }
  for (const auto& [key, fact] : executors) {
    const auto location = normalize(fact.location);
    const auto id = stable_id("executor", key, location);
    executor_ids.emplace(key, id);
    model.executors.push_back({id, fact.type, {}, {}, location});
  }

  std::map<std::string, std::size_t> executor_positions;
  for (std::size_t i = 0; i < model.executors.size(); ++i) {
    for (const auto& [key, id] : executor_ids) if (id == model.executors[i].id) executor_positions[key] = i;
  }
  for (const auto& relation : facts.executor_nodes) {
    const auto owner = executor_positions.find(relation.owner_key);
    const auto target = node_ids.find(relation.target_key);
    if (owner != executor_positions.end() && target != node_ids.end()) model.executors[owner->second].nodes.push_back(target->second);
  }
  for (const auto& relation : facts.executor_callbackgroups) {
    const auto owner = executor_positions.find(relation.owner_key);
    const auto target = group_ids.find(relation.target_key);
    if (owner != executor_positions.end() && target != group_ids.end()) model.executors[owner->second].callbackgroups.push_back(target->second);
  }
  for (auto& executor : model.executors) { unique_sort(executor.nodes); unique_sort(executor.callbackgroups); }

  std::map<std::string, CallbackFact> callbacks;
  for (const auto& fact : facts.callbacks) callbacks.emplace(fact.key, fact);
  for (const auto& [key, fact] : callbacks) {
    const auto location = normalize(fact.location);
    std::optional<std::string> function, node, group;
    if (fact.function_key) function = stable_id("function", *fact.function_key, {});
    if (fact.node_key) { const auto found = node_ids.find(*fact.node_key); if (found != node_ids.end()) node = found->second; }
    std::string group_key;
    if (fact.callback_group_key) group_key = *fact.callback_group_key;
    else if (fact.node_key) group_key = *fact.node_key + "#implicit-default-group";
    if (!group_key.empty()) { const auto found = group_ids.find(group_key); if (found != group_ids.end()) group = found->second; }
    model.callbacks.push_back({stable_id("callback", key, location), fact.kind, function, node, group, location});
  }
  std::map<std::string, SpinFact> spins;
  for (const auto& fact : facts.spins) spins.emplace(fact.key, fact);
  for (const auto& [key, fact] : spins) {
    const auto location = normalize(fact.location);
    std::optional<std::string> executor, node;
    if (fact.executor_key) { const auto found = executor_ids.find(*fact.executor_key); if (found != executor_ids.end()) executor = found->second; }
    if (fact.node_key) { const auto found = node_ids.find(*fact.node_key); if (found != node_ids.end()) node = found->second; }
    model.spins.push_back({stable_id("spin", key, location), fact.kind, executor, node, location});
  }
  std::sort(model.nodes.begin(), model.nodes.end(), ordered<Node>);
  std::sort(model.callbacks.begin(), model.callbacks.end(), ordered<Callback>);
  std::sort(model.callbackgroups.begin(), model.callbackgroups.end(), ordered<CallbackGroup>);
  std::sort(model.executors.begin(), model.executors.end(), ordered<Executor>);
  std::sort(model.spins.begin(), model.spins.end(), ordered<Spin>);
  return model;
}
}  // namespace ros2sa
