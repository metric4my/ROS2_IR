#include <chrono>
#include <thread>
#include <memory>
#include "rclcpp/rclcpp.hpp"

using namespace std::chrono_literals;

class SelfRaceNode : public rclcpp::Node {
public:
  SelfRaceNode() : Node("self_race_node") {
    group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::Reentrant
    );

    rclcpp::TimerBase::Options opt;
    opt.callback_group = group_;

    timer_ = this->create_wall_timer(
      1ms,
      std::bind(&SelfRaceNode::timer_cb, this),
      opt
    );
  }

private:
  void timer_cb() {
    int old = counter_;          // READ this.counter_
    std::this_thread::sleep_for(10ms);
    counter_ = old + 1;          // WRITE this.counter_
  }

  int counter_ = 0;
  rclcpp::CallbackGroup::SharedPtr group_;
  rclcpp::TimerBase::SharedPtr timer_;
};

int main(int argc, char ** argv) {
  rclcpp::init(argc, argv);
  auto node = std::make_shared<SelfRaceNode>();

  rclcpp::executors::MultiThreadedExecutor exec;
  exec.add_node(node);
  exec.spin();

  rclcpp::shutdown();
  return 0;
}