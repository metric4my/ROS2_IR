#include <chrono>
#include <memory>
#include "rclcpp/rclcpp.hpp"
#include "std_msgs/msg/int32.hpp"

using namespace std::chrono_literals;

class RaceNode : public rclcpp::Node {
public:
  RaceNode() : Node("race_node") {
    sub_group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::MutuallyExclusive
    );

    timer_group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::MutuallyExclusive
    );

    rclcpp::SubscriptionOptions sub_opt;
    sub_opt.callback_group = sub_group_;

    sub_ = this->create_subscription<std_msgs::msg::Int32>(
      "number",
      10,
      std::bind(&RaceNode::sub_cb, this, std::placeholders::_1),
      sub_opt
    );

    rclcpp::TimerBase::Options timer_opt;
    timer_opt.callback_group = timer_group_;

    timer_ = this->create_wall_timer(
      1ms,
      std::bind(&RaceNode::timer_cb, this),
      timer_opt
    );
  }

private:
  void sub_cb(const std_msgs::msg::Int32::SharedPtr msg) {
    latest_value_ = msg->data;   // WRITE this.latest_value_
  }

  void timer_cb() {
    RCLCPP_INFO(this->get_logger(), "value = %d", latest_value_);
    // READ this.latest_value_
  }

  int latest_value_ = 0;

  rclcpp::CallbackGroup::SharedPtr sub_group_;
  rclcpp::CallbackGroup::SharedPtr timer_group_;

  rclcpp::Subscription<std_msgs::msg::Int32>::SharedPtr sub_;
  rclcpp::TimerBase::SharedPtr timer_;
};

int main(int argc, char ** argv) {
  rclcpp::init(argc, argv);
  auto node = std::make_shared<RaceNode>();

  rclcpp::executors::MultiThreadedExecutor exec;
  exec.add_node(node);
  exec.spin();

  rclcpp::shutdown();
  return 0;
}