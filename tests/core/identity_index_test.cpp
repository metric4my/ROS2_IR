#include "test.hpp"
#include "ros2sa/global_symbol_index.hpp"
#include "ros2sa/stable_id.hpp"

using namespace ros2sa;

TEST_CASE("stable ids are deterministic and kind separated") {
  const auto a = stable_id("node", "usr:c:@S@MyNode", {"include/my_node.hpp", 7, 1});
  const auto b = stable_id("node", "usr:c:@S@MyNode", {"include/my_node.hpp", 7, 1});
  const auto c = stable_id("callback", "usr:c:@S@MyNode", {"include/my_node.hpp", 7, 1});
  CHECK_EQ(a, b);
  CHECK(a != c);
  CHECK(a.rfind("node-", 0) == 0);
}

TEST_CASE("global index merges repeated declarations and keeps definition") {
  GlobalSymbolIndex index;
  index.observe({"c:@S@MyNode@F@on_msg#", "demo::MyNode::on_msg", "void ()", {"include/my_node.hpp", 10, 3}, std::nullopt});
  index.observe({"c:@S@MyNode@F@on_msg#", "demo::MyNode::on_msg", "void ()", {"include/my_node.hpp", 10, 3}, std::nullopt});
  index.observe({"c:@S@MyNode@F@on_msg#", "demo::MyNode::on_msg", "void ()", {"include/my_node.hpp", 10, 3}, SourceLocation{"src/my_node.cpp", 20, 1}});
  CHECK_EQ(index.size(), std::size_t{1});
  const auto* record = index.find("c:@S@MyNode@F@on_msg#");
  CHECK(record != nullptr);
  CHECK_EQ(record->definition->file, std::string("src/my_node.cpp"));
}
