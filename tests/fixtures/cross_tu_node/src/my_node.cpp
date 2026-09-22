#include "my_node.hpp"

#include <functional>

namespace demo {
MyNode::MyNode() : Node("cross_tu_node") {
  auto callback = std::bind(&MyNode::on_message, this, std::placeholders::_1);
  subscription_ = create_subscription<std_msgs::msg::String>("input", 10, callback);
}

void MyNode::on_message(std_msgs::msg::String::ConstSharedPtr message) {
  RCLCPP_INFO(get_logger(), "%s", message->data.c_str());
}
}  // namespace demo
