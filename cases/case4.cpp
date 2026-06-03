#include <chrono>
#include <memory>
#include "rclcpp/rclcpp.hpp"
#include "std_srvs/srv/set_bool.hpp"

using namespace std::chrono_literals;

class ServiceRaceNode : public rclcpp::Node {
public:
  ServiceRaceNode() : Node("service_race_node") {
    service_group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::MutuallyExclusive
    );

    timer_group_ = this->create_callback_group(
      rclcpp::CallbackGroupType::MutuallyExclusive
    );

    service_ = this->create_service<std_srvs::srv::SetBool>(
      "set_enabled",
      std::bind(
        &ServiceRaceNode::service_cb,
        this,
        std::placeholders::_1,
        std::placeholders::_2
      ),
      rmw_qos_profile_services_default,
      service_group_
    );

    rclcpp::TimerBase::Options opt;
    opt.callback_group = timer_group_;

    timer_ = this->create_wall_timer(
      1ms,
      std::bind(&ServiceRaceNode::timer_cb, this),
      opt
    );
  }

private:
  void service_cb(
    const std::shared_ptr<std_srvs::srv::SetBool::Request> req,
    std::shared_ptr<std_srvs::srv::SetBool::Response> res
  ) {
    enabled_ = req->data;      // WRITE this.enabled_
    res->success = true;
  }

  void timer_cb() {
    if (enabled_) {            // READ this.enabled_
      RCLCPP_INFO(this->get_logger(), "enabled");
    }
  }

  bool enabled_ = false;

  rclcpp::CallbackGroup::SharedPtr service_group_;
  rclcpp::CallbackGroup::SharedPtr timer_group_;

  rclcpp::Service<std_srvs::srv::SetBool>::SharedPtr service_;
  rclcpp::TimerBase::SharedPtr timer_;
};

int main(int argc, char ** argv) {
  rclcpp::init(argc, argv);
  auto node = std::make_shared<ServiceRaceNode>();

  rclcpp::executors::MultiThreadedExecutor exec;
  exec.add_node(node);
  exec.spin();

  rclcpp::shutdown();
  return 0;
}