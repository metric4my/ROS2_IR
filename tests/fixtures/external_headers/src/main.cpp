#include <memory>
#include <rclcpp/rclcpp.hpp>
class ProjectNode : public rclcpp::Node { public: ProjectNode() : Node("project") {} };
int main(int argc, char** argv) { rclcpp::init(argc, argv); rclcpp::spin_some(std::make_shared<ProjectNode>()); }
