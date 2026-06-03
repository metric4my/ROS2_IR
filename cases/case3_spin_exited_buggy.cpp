// case3_spin_exited_buggy.cpp
// Bug pattern from rclcpp PR #3057:
// spin_exited is written by a spinner thread and read by the main/test thread.
// Expected static detector result: report a data race on spin_exited.

#include <rclcpp/rclcpp.hpp>

#include <chrono>
#include <future>
#include <memory>
#include <thread>

using namespace std::chrono_literals;

class Case3SpinExitedBuggy : public rclcpp::Node
{
public:
  Case3SpinExitedBuggy()
  : rclcpp::Node("case3_spin_exited_buggy")
  {}

  void run()
  {
    rclcpp::executors::SingleThreadedExecutor executor;
    executor.add_node(shared_from_this());

    bool spin_exited = false;

    std::promise<void> promise;
    auto future = promise.get_future();

    std::thread spinner([&]() {
      auto ret = executor.spin_until_future_complete(future, 10ms);
      (void)ret;

      // WRITE in spinner thread.
      spin_exited = true;
    });

    auto start = std::chrono::steady_clock::now();
    while (
      !spin_exited &&                           // READ in main/test thread.
      std::chrono::steady_clock::now() - start < 1s)
    {
      std::this_thread::sleep_for(1ms);
    }

    promise.set_value();
    executor.cancel();
    spinner.join();
    executor.remove_node(shared_from_this());
  }
};

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  auto node = std::make_shared<Case3SpinExitedBuggy>();
  node->run();
  rclcpp::shutdown();
  return 0;
}
