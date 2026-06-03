// case2_timer_completed_buggy.cpp
// Bug pattern from rclcpp PR #3057:
// timer_completed is written by a timer callback and read by the main/test thread.
// Expected static detector result: report a data race on timer_completed.

#include <rclcpp/rclcpp.hpp>

#include <chrono>
#include <memory>
#include <thread>

using namespace std::chrono_literals;

class Case2TimerCompletedBuggy : public rclcpp::Node
{
public:
  Case2TimerCompletedBuggy()
  : rclcpp::Node("case2_timer_completed_buggy")
  {}

  void run()
  {
    rclcpp::executors::SingleThreadedExecutor executor;

    bool timer_completed = false;

    auto timer = this->create_wall_timer(
      1ms,
      [&]() {
        // WRITE in timer callback/executor thread.
        timer_completed = true;
      });

    executor.add_node(shared_from_this());

    std::thread spinner([&]() {
      executor.spin();
    });

    auto start = std::chrono::steady_clock::now();
    while (
      !timer_completed &&                       // READ in main/test thread.
      std::chrono::steady_clock::now() - start < 1s)
    {
      std::this_thread::sleep_for(1ms);
    }

    executor.cancel();
    spinner.join();
    executor.remove_node(shared_from_this());
  }
};

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  auto node = std::make_shared<Case2TimerCompletedBuggy>();
  node->run();
  rclcpp::shutdown();
  return 0;
}
