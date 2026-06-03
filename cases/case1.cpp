#include <chrono>
#include <memory>
#include "rclcpp/rclcpp.hpp"

using namespace std::chrono_literals;

class RaceNode : public rclcpp::Node {
public:
  RaceNode() : Node("race_node") {
    group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::Reentrant
    );

    rclcpp::TimerBase::Options opt;
    opt.callback_group = group_;

    timer1_ = this->create_wall_timer(
      1ms,
      std::bind(&RaceNode::timer1_cb, this),
      opt
    );

    timer2_ = this->create_wall_timer(
      1ms,
      std::bind(&RaceNode::timer2_cb, this),
      opt
    );
  }

private:
  void timer1_cb() {
    counter_++;   // READ_WRITE this.counter_
  }

  void timer2_cb() {
    counter_++;   // READ_WRITE this.counter_
  }

  int counter_ = 0;
  rclcpp::CallbackGroup::SharedPtr group_;
  rclcpp::TimerBase::SharedPtr timer1_;
  rclcpp::TimerBase::SharedPtr timer2_;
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