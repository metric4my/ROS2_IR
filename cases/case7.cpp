#include <example_interfaces/srv/add_two_ints.hpp>
#include <rclcpp/rclcpp.hpp>

#include <cinttypes>

using AddTwoInts = example_interfaces::srv::AddTwoInts;

int main(int argc, char* argv[])
{
  rclcpp::init(argc, argv);

  auto node = rclcpp::Node::make_shared("minimal_client");
  auto cb_group = node->create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
  using example_interfaces::srv::AddTwoInts;
  auto client = node->create_client<AddTwoInts>("add_two_ints", rmw_qos_profile_services_default, cb_group);

  auto req = std::make_shared<AddTwoInts::Request>();
  req->a = 1;
  req->b = 2;

  while (!client->wait_for_service(std::chrono::seconds(1))) {
    if (!rclcpp::ok()) {
      RCLCPP_ERROR(
        node->get_logger(),
        "client interrupted while waiting for service to appear.");
    }
    RCLCPP_INFO(node->get_logger(), "waiting for service to appear...");
  }

  auto timer = node->create_wall_timer(std::chrono::milliseconds(10), [&]() {
    auto fut = client->async_send_request(req);
    auto result = fut.get();
    RCLCPP_INFO(node->get_logger(), "result of %" PRId64 " + %" PRId64 " = %" PRId64, req->a, req->b, result->sum);
  });

  rclcpp::executors::MultiThreadedExecutor executor;
  executor.add_node(node);
  executor.spin();

  return 0;
}