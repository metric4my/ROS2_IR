#include "test.hpp"
#include "ros2sa/json_exporter.hpp"
#include "ros2sa/simple_json.hpp"

using namespace ros2sa;

TEST_CASE("exporter emits exactly five root arrays and null unresolved values") {
  ProjectModel model;
  model.nodes.push_back({"node-1", "N", "demo::N", {"src/n.cpp", 1, 1}});
  model.callbacks.push_back({"callback-1", "timer", std::nullopt, std::nullopt, std::nullopt, {"src/a.cpp", 1, 2}});
  model.callbackgroups.push_back({"group-1", "Reentrant", "node-1", false, {"src/n.cpp", 2, 1}});
  model.executors.push_back({"executor-1", "demo::Executor", {"node-1"}, {"group-1"}, {"src/main.cpp", 3, 1}});
  model.spins.push_back({"spin-1", "member", "executor-1", std::nullopt, {"src/main.cpp", 4, 1}});
  const auto text = export_json(model);
  const auto root = json::parse(text);
  CHECK_EQ(root.object().size(), std::size_t{5});
  CHECK(root.get("nodes") != nullptr);
  CHECK(root.get("callbacks") != nullptr);
  CHECK(root.get("callbackgroups") != nullptr);
  CHECK(root.get("executors") != nullptr);
  CHECK(root.get("spins") != nullptr);
  CHECK_EQ(root.get("nodes")->array().size(), std::size_t{1});
  CHECK_EQ(root.get("callbacks")->array().size(), std::size_t{1});
  CHECK_EQ(root.get("callbackgroups")->array().size(), std::size_t{1});
  CHECK_EQ(root.get("executors")->array().size(), std::size_t{1});
  CHECK_EQ(root.get("spins")->array().size(), std::size_t{1});
  CHECK(text.find("\"function\": null") != std::string::npos);
  CHECK(text.find("usr") == std::string::npos);
}
