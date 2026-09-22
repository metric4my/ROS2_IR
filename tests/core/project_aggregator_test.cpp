#include "test.hpp"
#include "ros2sa/project_aggregator.hpp"

using namespace ros2sa;

TEST_CASE("aggregator merges cross-TU facts and resolves relationships") {
  ProjectFacts facts;
  facts.nodes.push_back({"node-var", "node", "demo::MyNode", {"include/my_node.hpp", 6, 1}});
  facts.nodes.push_back({"node-var", "node", "demo::MyNode", {"include/my_node.hpp", 6, 1}});
  facts.callbacks.push_back({"sub-call", "subscription", "c:@S@MyNode@F@on_msg#", "node-var", std::nullopt, {"src/my_node.cpp", 12, 3}});
  facts.executors.push_back({"exec-var", "rclcpp::executors::SingleThreadedExecutor", {"src/main.cpp", 7, 3}});
  facts.executor_nodes.push_back({"exec-var", "node-var"});
  facts.spins.push_back({"spin-call", "member", "exec-var", std::nullopt, {"src/main.cpp", 9, 3}});

  const auto model = ProjectAggregator("/workspace").aggregate(facts);
  CHECK_EQ(model.nodes.size(), std::size_t{1});
  CHECK_EQ(model.callbacks.size(), std::size_t{1});
  CHECK_EQ(model.callbackgroups.size(), std::size_t{1});
  CHECK(model.callbackgroups.front().implicit);
  CHECK_EQ(model.callbacks.front().callbackgroup, std::optional<std::string>(model.callbackgroups.front().id));
  CHECK_EQ(model.executors.front().nodes.front(), model.nodes.front().id);
  CHECK_EQ(model.spins.front().executor, std::optional<std::string>(model.executors.front().id));
}

TEST_CASE("aggregator keeps unresolved references stable") {
  ProjectFacts facts;
  facts.callbacks.push_back({"unknown-callback", "timer", std::nullopt, std::nullopt, std::nullopt, {"src/a.cpp", 2, 1}});
  const auto model = ProjectAggregator("/workspace").aggregate(facts);
  CHECK_EQ(model.callbacks.size(), std::size_t{1});
  CHECK(!model.callbacks.front().function);
  CHECK(!model.callbacks.front().node);
  CHECK(model.callbackgroups.empty());
}

TEST_CASE("aggregator resolves explicit callback groups and executor groups") {
  ProjectFacts facts;
  facts.nodes.push_back({"node", "Node", "demo::Node", {"src/node.cpp", 1, 1}});
  facts.callbackgroups.push_back({"group", "Reentrant", "node", false, {"src/node.cpp", 2, 1}});
  facts.callbacks.push_back({"callback", "subscription", "function", "node", "group", {"src/node.cpp", 3, 1}});
  facts.executors.push_back({"executor", "demo::Executor", {"src/main.cpp", 1, 1}});
  facts.executor_callbackgroups.push_back({"executor", "group"});
  const auto model = ProjectAggregator(".").aggregate(facts);
  CHECK_EQ(model.callbackgroups.size(), std::size_t{1});
  CHECK(!model.callbackgroups.front().implicit);
  CHECK_EQ(model.callbacks.front().callbackgroup, std::optional<std::string>(model.callbackgroups.front().id));
  CHECK_EQ(model.executors.front().callbackgroups.front(), model.callbackgroups.front().id);
}
