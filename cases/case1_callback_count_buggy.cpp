// case1_callback_count_buggy.cpp
// Bug pattern from rclcpp PR #3057:
// A subscription callback writes callback_count_, while another thread reads it.
// Expected static detector result: report a data race on callback_count_.

#include <rclcpp/rclcpp.hpp>
#include <test_msgs/msg/empty.hpp>

#include <chrono>
#include <memory>
#include <thread>

using namespace std::chrono_literals;

class Case1CallbackCountBuggy : public rclcpp::Node
{
public:
  Case1CallbackCountBuggy()
  : rclcpp::Node("case1_callback_count_buggy")
  {
    pub_ = this->create_publisher<test_msgs::msg::Empty>("case1_topic", 10);

    sub_ = this->create_subscription<test_msgs::msg::Empty>(
      "case1_topic",
      10,
      [this](test_msgs::msg::Empty::ConstSharedPtr) {
        // WRITE in callback/executor thread.
        callback_count_++;
      });
  }

  void run()
  {
    rclcpp::executors::SingleThreadedExecutor executor;
    executor.add_node(shared_from_this());

    std::thread spinner([&]() {
      executor.spin();
    });

    auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < 1s) {
      pub_->publish(test_msgs::msg::Empty());

      // READ in main/test thread.
      if (callback_count_ > 0) {
        break;
      }

      std::this_thread::sleep_for(1ms);
    }

    executor.cancel();
    spinner.join();
    executor.remove_node(shared_from_this());
  }

private:
  rclcpp::Publisher<test_msgs::msg::Empty>::SharedPtr pub_;
  rclcpp::Subscription<test_msgs::msg::Empty>::SharedPtr sub_;

  int callback_count_ = 0;
};

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  auto node = std::make_shared<Case1CallbackCountBuggy>();
  node->run();
  rclcpp::shutdown();
  return 0;
}
