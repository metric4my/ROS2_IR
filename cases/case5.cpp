#include <memory>
#include "rclcpp/rclcpp.hpp"
#include "rclcpp_action/rclcpp_action.hpp"
#include "example_interfaces/action/fibonacci.hpp"

class ActionRaceNode : public rclcpp::Node {
public:
  using Fibonacci = example_interfaces::action::Fibonacci;
  using GoalHandleFibonacci = rclcpp_action::ClientGoalHandle<Fibonacci>;

  ActionRaceNode() : Node("action_race_node") {
    group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::Reentrant
    );

    client_ = rclcpp_action::create_client<Fibonacci>(
      this,
      "fibonacci",
      group_
    );
  }

  void send_goal() {
    Fibonacci::Goal goal;
    goal.order = 10;

    auto options = rclcpp_action::Client<Fibonacci>::SendGoalOptions();

    options.feedback_callback =
      std::bind(
        &ActionRaceNode::feedback_cb,
        this,
        std::placeholders::_1,
        std::placeholders::_2
      );

    options.result_callback =
      std::bind(
        &ActionRaceNode::result_cb,
        this,
        std::placeholders::_1
      );

    client_->async_send_goal(goal, options);
  }

private:
  void feedback_cb(
    GoalHandleFibonacci::SharedPtr,
    const std::shared_ptr<const Fibonacci::Feedback> feedback
  ) {
    last_value_ = feedback->partial_sequence.back();
    // WRITE this.last_value_
  }

  void result_cb(const GoalHandleFibonacci::WrappedResult &) {
    RCLCPP_INFO(this->get_logger(), "last = %d", last_value_);
    // READ this.last_value_
  }

  int last_value_ = 0;

  rclcpp::CallbackGroup::SharedPtr group_;
  rclcpp_action::Client<Fibonacci>::SharedPtr client_;
};

int main(int argc, char ** argv) {
  rclcpp::init(argc, argv);
  auto node = std::make_shared<ActionRaceNode>();
  node->send_goal();

  rclcpp::executors::MultiThreadedExecutor exec;
  exec.add_node(node);
  exec.spin();

  rclcpp::shutdown();
  return 0;
}