#include "test.hpp"
#include "ros2sa/semantic_catalog.hpp"

using namespace ros2sa;

TEST_CASE("semantic catalog loads and indexes resolved names") {
  const auto catalog = SemanticCatalog::from_json(R"({
    "node_types":["rclcpp::Node"],
    "callback_group_factory":{"qualified_name":"rclcpp::Node::create_callback_group","group_type_arg":0},
    "callback_factories":[{"qualified_name":"rclcpp::Node::create_subscription","kind":"subscription","callback_arg":2,"options_arg":3,"callback_group_field":"callback_group"}],
    "executor_types":["rclcpp::executors::SingleThreadedExecutor"],
    "spin_apis":["rclcpp::spin"],
    "executor_add_node_apis":["rclcpp::Executor::add_node"],
    "executor_add_callback_group_apis":["rclcpp::Executor::add_callback_group"],
    "executor_spin_apis":["rclcpp::Executor::spin"]
  })");
  CHECK(catalog.is_node_type("rclcpp::Node"));
  CHECK(catalog.is_executor_type("rclcpp::executors::SingleThreadedExecutor"));
  CHECK(catalog.is_spin_api("rclcpp::spin"));
  CHECK(catalog.is_executor_add_node_api("rclcpp::Executor::add_node"));
  CHECK(catalog.is_executor_spin_api("rclcpp::Executor::spin"));
  const auto* factory = catalog.callback_factory("rclcpp::Node::create_subscription");
  CHECK(factory != nullptr);
  CHECK_EQ(factory->callback_arg, std::size_t{2});
  CHECK_EQ(factory->options_arg.value(), std::size_t{3});
}

TEST_CASE("semantic catalog rejects missing required arrays") {
  bool rejected = false;
  try { (void)SemanticCatalog::from_json(R"({"node_types":[]})"); }
  catch (const CatalogError&) { rejected = true; }
  CHECK(rejected);
}
