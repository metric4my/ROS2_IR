#pragma once

#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/string.hpp>

namespace demo {
class MyNode final : public rclcpp::Node {
 public:
  MyNode();

 private:
  void on_message(std_msgs::msg::String::ConstSharedPtr message);
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr subscription_;
};
}  // namespace demo
