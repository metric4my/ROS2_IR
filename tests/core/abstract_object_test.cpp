#include "test.hpp"
#include "ros2sa/abstract_object.hpp"

using namespace ros2sa;

namespace {
DeclarationIdentity counter_field() {
  return {"c:@S@Node@FI@counter_", "Node::counter_"};
}

AbstractObjectIdentity local_object(const std::string& usr, const std::string& name) {
  return {{BaseObjectKind::instance, usr, name, ObjectResolution::resolved}, {},
          ObjectResolution::resolved, ""};
}
}  // namespace

TEST_CASE("parameter field paths bind to distinct caller objects") {
  const RelativeObjectPath relative{FormalObjectBase::parameter(0), {counter_field()}};
  ObjectBindingEnvironment a_binding;
  a_binding.parameters.emplace(0, local_object("c:a", "a"));
  ObjectBindingEnvironment b_binding;
  b_binding.parameters.emplace(0, local_object("c:b", "b"));

  const auto a = bind_object_path(relative, a_binding);
  const auto b = bind_object_path(relative, b_binding);
  CHECK_EQ(relative.display_name(), std::string("param0.counter_"));
  CHECK_EQ(a.display_name(), std::string("a.counter_"));
  CHECK_EQ(b.display_name(), std::string("b.counter_"));
  CHECK(a.stable_key() != b.stable_key());
  CHECK_EQ(a.fields.front().declaration_usr, b.fields.front().declaration_usr);
}

TEST_CASE("this field path binds through the receiver object") {
  const RelativeObjectPath relative{FormalObjectBase::this_object(), {counter_field()}};
  ObjectBindingEnvironment bindings;
  bindings.receiver = local_object("c:node", "node");
  const auto bound = bind_object_path(relative, bindings);
  CHECK_EQ(relative.display_name(), std::string("this.counter_"));
  CHECK_EQ(bound.display_name(), std::string("node.counter_"));
  CHECK_EQ(bound.resolution, ObjectResolution::resolved);
}

TEST_CASE("global and static paths need no call site substitution") {
  const BaseObjectIdentity global{BaseObjectKind::global_static, "c:@global", "global_state",
                                  ObjectResolution::resolved};
  const RelativeObjectPath relative{FormalObjectBase::concrete(global), {counter_field()}};
  const auto bound = bind_object_path(relative, {});
  CHECK_EQ(bound.display_name(), std::string("global_state.counter_"));
  CHECK_EQ(bound.base.symbol_id, std::string("c:@global"));
  CHECK_EQ(bound.resolution, ObjectResolution::resolved);
}

TEST_CASE("missing and may alias bindings remain explicit") {
  const RelativeObjectPath relative{FormalObjectBase::parameter(0), {counter_field()}};
  const auto unresolved = bind_object_path(relative, {});
  CHECK_EQ(unresolved.resolution, ObjectResolution::unresolved);
  CHECK(unresolved.stable_key().find("unresolved") != std::string::npos);

  ObjectBindingEnvironment bindings;
  bindings.parameters.emplace(
      0, AbstractObjectIdentity{{BaseObjectKind::instance, "alias:set:1", "candidate",
                                 ObjectResolution::may_alias},
                                {}, ObjectResolution::may_alias, "alias:set:1"});
  const auto ambiguous = bind_object_path(relative, bindings);
  CHECK_EQ(ambiguous.resolution, ObjectResolution::may_alias);
  CHECK_EQ(ambiguous.alias_class, std::string("alias:set:1"));
}
