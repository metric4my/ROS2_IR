#include "shared_node.hpp"
#include <memory>
int main(int argc, char** argv) { rclcpp::init(argc, argv); rclcpp::spin(std::make_shared<SharedNode>()); }
