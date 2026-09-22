#include <memory>
#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/string.hpp>

class GroupNode : public rclcpp::Node {
 public:
  GroupNode() : Node("group") {
    auto group = create_callback_group(rclcpp::CallbackGroupType::Reentrant);
    auto alias = group;
    rclcpp::SubscriptionOptions options;
    options.callback_group = alias;
    subscription_ = create_subscription<std_msgs::msg::String>("input", 10, [](auto) {}, options);
  }
 private:
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr subscription_;
};
int main(int argc, char** argv) { rclcpp::init(argc, argv); auto node=std::make_shared<GroupNode>(); rclcpp::executors::MultiThreadedExecutor executor; executor.add_node(node); executor.spin(); }
