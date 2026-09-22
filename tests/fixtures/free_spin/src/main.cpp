#include <memory>
#include <rclcpp/rclcpp.hpp>
class FreeSpinNode : public rclcpp::Node { public: FreeSpinNode() : Node("free") {} };
int main(int argc, char** argv) { rclcpp::init(argc, argv); auto node=std::make_shared<FreeSpinNode>(); rclcpp::spin(node); }
