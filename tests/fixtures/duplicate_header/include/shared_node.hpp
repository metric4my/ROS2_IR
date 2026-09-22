#pragma once
#include <rclcpp/rclcpp.hpp>
class SharedNode : public rclcpp::Node { public: SharedNode() : Node("shared") {} };
