#include <functional>
#include <memory>
#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/string.hpp>

class AliasNode : public rclcpp::Node {
 public:
  AliasNode() : Node("alias") {
    auto first = std::bind(&AliasNode::receive, this, std::placeholders::_1);
    std::function<void(std_msgs::msg::String::ConstSharedPtr)> second = first;
    auto third = second;
    subscription_ = create_subscription<std_msgs::msg::String>("input", 10, third);
  }
 private:
  void receive(std_msgs::msg::String::ConstSharedPtr) {}
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr subscription_;
};

int main(int argc, char** argv) { rclcpp::init(argc, argv); rclcpp::spin(std::make_shared<AliasNode>()); rclcpp::shutdown(); }
