#include <chrono>
#include <memory>
#include "rclcpp/rclcpp.hpp"

using AddTwoInts = example_interfaces::srv::AddTwoInts;

int main(int argc, char ** argv) {
  rclcpp::init(argc, argv);

  auto node = rclcpp::Node::make_shared("minimal_client");

  auto cb_group = node->create_callback_group(
    rclcpp::CallbackGroupType::MutuallyExclusive
  );

  auto client = node->create_client<AddTwoInts>(
    "add_two_ints",
    rmw_qos_profile_services_default,
    cb_group
  );

  auto timer = node->create_wall_timer(
    std::chrono::milliseconds(10),
    [&]() {
      auto req = std::make_shared<AddTwoInts::Request>();
      auto fut = client->async_send_request(req);
      auto result = fut.get();
    },
    cb_group
  );

  rclcpp::executors::MultiThreadedExecutor executor;
  executor.add_node(node);
  executor.spin();

  rclcpp::shutdown();
  return 0;
}