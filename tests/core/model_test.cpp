#include "test.hpp"
#include "ros2sa/model.hpp"

using namespace ros2sa;

TEST_CASE("model represents all five output entity kinds") {
  ProjectModel model;
  model.nodes.push_back(Node{"node-1", "MyNode", "demo::MyNode", {"src/my_node.cpp", 5, 1}});
  model.callbackgroups.push_back(CallbackGroup{"group-1", "MutuallyExclusive", "node-1", false, {"src/my_node.cpp", 8, 3}});
  model.callbacks.push_back(Callback{"callback-1", "subscription", "c:@S@MyNode@F@on_msg#", "node-1", "group-1", {"src/my_node.cpp", 10, 3}});
  model.executors.push_back(Executor{"executor-1", "rclcpp::executors::SingleThreadedExecutor", {"node-1"}, {"group-1"}, {"src/main.cpp", 7, 3}});
  model.spins.push_back(Spin{"spin-1", "member", "executor-1", std::nullopt, {"src/main.cpp", 9, 3}});

  CHECK_EQ(model.nodes.size(), std::size_t{1});
  CHECK_EQ(model.callbacks.front().node.value(), std::string("node-1"));
  CHECK_EQ(model.callbackgroups.front().node.value(), std::string("node-1"));
  CHECK_EQ(model.executors.front().nodes.front(), std::string("node-1"));
  CHECK_EQ(model.spins.front().executor.value(), std::string("executor-1"));
}

TEST_CASE("unresolved references remain explicitly empty") {
  Callback callback{"callback-1", "timer", std::nullopt, std::nullopt, std::nullopt, {"src/a.cpp", 1, 1}};
  Spin spin{"spin-1", "free", std::nullopt, std::nullopt, {"src/a.cpp", 2, 1}};
  CHECK(!callback.function.has_value());
  CHECK(!callback.node.has_value());
  CHECK(!spin.executor.has_value());
  CHECK(!spin.node.has_value());
}
